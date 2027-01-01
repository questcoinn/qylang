#include "lsp.hpp"

#include <cstdio>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostic.hpp"
#include "driver.hpp"
#include "json.hpp"
#include "lexer.hpp"
#include "source.hpp"

namespace qy {

namespace {

using json::Value;

// JSON-RPC 에러 코드
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;

// ================= 메시지 읽고 쓰기 =================
// 메시지마다 "Content-Length: N\r\n\r\n" 헤더 뒤에 N바이트 JSON 본문이 온다.

// 입력이 끝났거나 헤더가 깨졌으면 nullopt
std::optional<std::string> read_message() {
    std::optional<size_t> length;
    for (;;) {
        std::string line;
        int c;
        while ((c = std::getchar()) != EOF && c != '\n') line.push_back(static_cast<char>(c));
        if (c == EOF) return std::nullopt;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;  // 헤더 끝
        constexpr std::string_view kLength = "Content-Length:";
        if (line.compare(0, kLength.size(), kLength) == 0) {
            length = std::strtoull(line.c_str() + kLength.size(), nullptr, 10);
        }
        // Content-Type 같은 다른 헤더는 쓰지 않는다
    }
    if (!length) return std::nullopt;
    std::string body(*length, '\0');
    if (std::fread(body.data(), 1, body.size(), stdin) != body.size()) return std::nullopt;
    return body;
}

void write_message(const Value& msg) {
    std::string body = msg.dump();
    std::printf("Content-Length: %zu\r\n\r\n", body.size());
    std::fwrite(body.data(), 1, body.size(), stdout);
    std::fflush(stdout);
}

void respond(const Value& id, Value result) {
    write_message(Value::object().set("jsonrpc", "2.0").set("id", id).set("result", std::move(result)));
}

void respond_error(const Value& id, int code, std::string message) {
    Value error = Value::object().set("code", code).set("message", std::move(message));
    write_message(Value::object().set("jsonrpc", "2.0").set("id", id).set("error", std::move(error)));
}

void notify(std::string method, Value params) {
    write_message(Value::object().set("jsonrpc", "2.0").set("method", std::move(method)).set("params", std::move(params)));
}

// ================= 파일 URI =================

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// file:///home/a%20b/x.qy → /home/a b/x.qy. file URI가 아니면 nullopt.
// 윈도우의 file:///c%3A/x.qy는 C:/x.qy로 바꾼다. 드라이브 문자는 에디터마다 대소문자가 달라 대문자로 맞춘다
std::optional<std::string> uri_to_path(std::string_view uri) {
    constexpr std::string_view kScheme = "file://";
    if (uri.substr(0, kScheme.size()) != kScheme) return std::nullopt;
    uri.remove_prefix(kScheme.size());
    std::string path;
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && hex_value(uri[i + 1]) >= 0 && hex_value(uri[i + 2]) >= 0) {
            path.push_back(static_cast<char>(hex_value(uri[i + 1]) * 16 + hex_value(uri[i + 2])));
            i += 2;
        } else {
            path.push_back(uri[i]);
        }
    }
#ifdef _WIN32
    if (path.size() >= 3 && path[0] == '/' && path[2] == ':') {
        path.erase(0, 1);
        if (path[0] >= 'a' && path[0] <= 'z') path[0] = static_cast<char>(path[0] - 'a' + 'A');
    }
#endif
    return path;
}

std::string path_to_uri(std::string_view path) {
    static const char* kHex = "0123456789ABCDEF";
    std::string uri = "file://";
#ifdef _WIN32
    // C:/x.qy → file:///C:/x.qy
    if (path.size() >= 2 && path[1] == ':') {
        uri.append("/").append(path.substr(0, 2));
        path.remove_prefix(2);
    }
#endif
    for (unsigned char c : path) {
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
                     c == '-' || c == '_' || c == '.' || c == '~';
        if (plain) {
            uri.push_back(static_cast<char>(c));
        } else {
            uri.push_back('%');
            uri.push_back(kHex[c >> 4]);
            uri.push_back(kHex[c & 15]);
        }
    }
    return uri;
}

// 열린 파일 표를 찾을 때 쓰는 경로. 같은 파일이 늘 같은 문자열이 되도록 정규화한다
std::optional<std::string> doc_path(std::string_view uri) {
    std::optional<std::string> path = uri_to_path(uri);
    if (!path) return std::nullopt;
    return std::filesystem::path(*path).lexically_normal().generic_string();
}

// LSP 위치를 전체 오프셋으로 바꾼다. 줄이 파일 밖이면 nullopt. 열이 줄보다 길면 줄 끝이다.
std::optional<uint32_t> offset_at(const SourceFile& file, const Value& pos) {
    std::optional<double> line = pos.get("line") ? pos.get("line")->as_number() : std::nullopt;
    std::optional<double> character = pos.get("character") ? pos.get("character")->as_number() : std::nullopt;
    if (!line || !character || *line < 0 || *line >= file.line_count()) return std::nullopt;
    uint32_t offset = file.line_start(static_cast<uint32_t>(*line) + 1);
    std::string_view text = file.text().substr(offset - file.base());
    double units = 0;
    size_t i = 0;
    while (i < text.size() && text[i] != '\n' && units < *character) {
        auto c = static_cast<unsigned char>(text[i]);
        units += c >= 0xF0 ? 2 : 1;
        i += utf8_char_len(c);
    }
    return offset + static_cast<uint32_t>(std::min(i, text.size()));
}

// ================= 진단 =================

// 전체 오프셋을 LSP 위치로 바꾼다. LSP의 줄과 열은 0부터 세고, 열은 UTF-16 코드 단위로 센다.
Value position(const SourceFile& file, uint32_t offset) {
    uint32_t line = file.line_col(offset).line;
    uint32_t start = file.line_start(line);
    std::string_view text = file.text().substr(start - file.base(), offset - start);
    uint32_t character = 0;
    for (unsigned char c : text) {
        if ((c & 0xC0) == 0x80) continue;      // UTF-8 이어지는 바이트
        character += (c >= 0xF0) ? 2 : 1;      // 4바이트 글자는 UTF-16에서 대리 쌍 두 개다
    }
    return Value::object().set("line", line - 1).set("character", character);
}

Value to_lsp(const SourceMap& sources, const Diagnostics::Message& m) {
    Value range;
    if (m.has_loc) {
        const SourceFile& file = sources.find(m.span.start);
        uint32_t end = std::max(m.span.start, m.span.end);
        range = Value::object().set("start", position(file, m.span.start)).set("end", position(file, end));
    } else {
        Value zero = Value::object().set("line", 0).set("character", 0);
        range = Value::object().set("start", zero).set("end", zero);
    }
    std::string message = m.message;
    if (!m.help.empty()) message += "\nhelp: " + m.help;
    return Value::object()
        .set("range", std::move(range))
        .set("severity", m.is_warning ? 2 : 1)  // 1: 에러, 2: 경고
        .set("source", "qylang")
        .set("message", std::move(message));
}

class Server {
public:
    int run() {
        for (;;) {
            std::optional<std::string> body = read_message();
            if (!body) return 1;  // exit 없이 입력이 끝났다
            std::optional<Value> msg = json::parse(*body);
            if (!msg || msg->kind() != Value::Kind::Object) {
                respond_error(Value(), kParseError, "invalid JSON message");
                continue;
            }
            const std::string* method = msg->get("method") ? msg->get("method")->as_string() : nullptr;
            if (!method) continue;  // 에디터가 보낸 응답. 서버는 요청을 보내지 않으므로 무시한다
            const Value* id = msg->get("id");
            static const Value kNoParams;
            const Value& params = msg->get("params") ? *msg->get("params") : kNoParams;
            if (*method == "exit") return shutdown_ ? 0 : 1;
            if (id) {
                handle_request(*id, *method, params);
            } else {
                handle_notification(*method, params);
            }
        }
    }

private:
    void handle_request(const Value& id, const std::string& method, const Value& params) {
        (void)params;
        if (shutdown_) {
            respond_error(id, kInvalidRequest, "server is shutting down");
        } else if (method == "initialize") {
            Value save = Value::object().set("includeText", false);
            // change 1: 고칠 때마다 파일 전체 내용을 받는다. 진단은 열 때와 저장할 때만 보낸다
            Value sync = Value::object().set("openClose", true).set("change", 1).set("save", std::move(save));
            // 점을 치면 에디터가 바로 자동 완성을 요청한다
            Value completion = Value::object().set("triggerCharacters", Value::array().push("."));
            Value capabilities = Value::object()
                                     .set("textDocumentSync", std::move(sync))
                                     .set("definitionProvider", true)
                                     .set("completionProvider", std::move(completion));
            respond(id, Value::object()
                            .set("capabilities", std::move(capabilities))
                            .set("serverInfo", Value::object().set("name", "qylang")));
        } else if (method == "textDocument/definition") {
            respond(id, definition(params));
        } else if (method == "textDocument/completion") {
            respond(id, completion(params));
        } else if (method == "shutdown") {
            shutdown_ = true;
            respond(id, Value());
        } else {
            respond_error(id, kMethodNotFound, "method not supported: " + method);
        }
    }

    void handle_notification(const std::string& method, const Value& params) {
        const Value* doc = params.get("textDocument");
        const std::string* uri = doc && doc->get("uri") ? doc->get("uri")->as_string() : nullptr;
        if (!uri) return;
        std::optional<std::string> path = doc_path(*uri);
        if (method == "textDocument/didOpen") {
            const std::string* text = doc->get("text") ? doc->get("text")->as_string() : nullptr;
            if (path && text) open_files_[*path] = *text;
            check(*uri);
        } else if (method == "textDocument/didChange") {
            // 전체 내용을 받기로 했으므로 마지막 변경이 새 내용이다
            const Value* changes = params.get("contentChanges");
            const Value* last = changes ? changes->last() : nullptr;
            const std::string* text = last && last->get("text") ? last->get("text")->as_string() : nullptr;
            if (path && text) open_files_[*path] = *text;
        } else if (method == "textDocument/didSave") {
            check(*uri);
        } else if (method == "textDocument/didClose") {
            if (path) open_files_.erase(*path);
            clear(*uri);
        }
        // 그 밖의 알림(initialized, $/setTrace 등)은 할 일이 없다
    }

    // uri 파일을 시작 파일로 검사하고, 메시지를 파일마다 나눠 보낸다
    void check(const std::string& uri) {
        std::optional<std::string> path = doc_path(uri);
        if (!path) return;

        SourceMap sources;
        Diagnostics diag(sources);
        Program program;
        std::string error;
        bool loaded = check_program(*path, open_files_, sources, diag, program, error);
        std::vector<Diagnostics::Message> messages = diag.take();
        if (!loaded) {
            std::fprintf(stderr, "qylang lsp: %s\n", error.c_str());
            messages.clear();
        }

        // 파일 순서(SourceMap에 넣은 순서)대로 보낸다. 시작 파일이 첫 번째다
        std::map<int, Value> by_file;
        for (const Diagnostics::Message& m : messages) {
            int file = m.has_loc ? sources.index_of(m.span.start) : 0;
            auto [it, _] = by_file.try_emplace(file, Value::array());
            it->second.push(to_lsp(sources, m));
        }
        std::vector<std::pair<std::string, Value>> out;
        out.emplace_back(uri, Value::array());  // 시작 파일은 메시지가 없어도 보내 지난 메시지를 지운다
        for (auto& [file, list] : by_file) {
            if (file == 0) {
                out[0].second = std::move(list);
            } else {
                out.emplace_back(path_to_uri(disk_path(sources.at(file).path())), std::move(list));
            }
        }

        // 지난번 검사에서 메시지를 보냈는데 이번에는 없는 파일은 빈 목록을 보내 지운다
        std::set<std::string>& before = published_[uri];
        std::set<std::string> now;
        for (auto& [file_uri, _] : out) {
            if (file_uri != uri) now.insert(file_uri);
        }
        for (const std::string& old : before) {
            if (!now.count(old)) out.emplace_back(old, Value::array());
        }
        before = std::move(now);

        for (auto& [file_uri, list] : out) publish(file_uri, std::move(list));
    }

    // 커서 위치의 이름이 가리키는 선언. 없으면 null
    Value definition(const Value& params) {
        const Value* doc = params.get("textDocument");
        const std::string* uri = doc && doc->get("uri") ? doc->get("uri")->as_string() : nullptr;
        const Value* pos = params.get("position");
        std::optional<std::string> path = uri ? doc_path(*uri) : std::nullopt;
        if (!path || !pos) return Value();

        SourceMap sources;
        Diagnostics diag(sources);
        Program program;
        std::string error;
        if (!check_program(*path, open_files_, sources, diag, program, error)) return Value();
        diag.take();  // 에러는 여기서 보내지 않는다
        std::optional<uint32_t> offset = offset_at(sources.at(0), *pos);
        if (!offset) return Value();

        // 커서를 품은 이름 중 가장 짧은 것. 커서가 이름 바로 뒤에 있어도 그 이름으로 본다
        const NameRef* best = nullptr;
        for (const NameRef& r : program.name_refs) {
            if (r.use.start <= *offset && *offset <= r.use.end && sources.index_of(r.use.start) == 0 &&
                (!best || r.use.end - r.use.start < best->use.end - best->use.start)) {
                best = &r;
            }
        }
        if (!best) return Value();
        int file = sources.index_of(best->def.start);
        const SourceFile& def_file = sources.at(file);
        std::string def_uri = file == 0 ? *uri : path_to_uri(disk_path(def_file.path()));
        Value range = Value::object()
                          .set("start", position(def_file, best->def.start))
                          .set("end", position(def_file, best->def.end));
        return Value::object().set("uri", std::move(def_uri)).set("range", std::move(range));
    }

    // 커서 위치에서 쓸 수 있는 이름. 낱말을 kCompletionName으로 바꿔 검사하고 의미 분석이 모은 것을 쓴다.
    // 의미 분석이 그 자리까지 가지 못했으면(문법 에러 등) 키워드만 준다
    Value completion(const Value& params) {
        const Value* doc = params.get("textDocument");
        const std::string* uri = doc && doc->get("uri") ? doc->get("uri")->as_string() : nullptr;
        const Value* pos = params.get("position");
        std::optional<std::string> path = uri ? doc_path(*uri) : std::nullopt;
        if (!path || !pos) return Value();

        std::string text;
        if (auto it = open_files_.find(*path); it != open_files_.end()) {
            text = it->second;
        } else {
            std::ifstream in(*path, std::ios::binary);
            if (!in) return Value();
            std::ostringstream ss;
            ss << in.rdbuf();
            text = ss.str();
        }
        std::optional<uint32_t> offset = offset_at(SourceFile(*path, text), *pos);
        if (!offset) return Value();

        // 커서가 걸친 낱말 전체를 바꾼다. 커서 뒤의 글자를 남기면 다른 이름이 되기 때문이다
        auto is_word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
        size_t start = *offset;
        size_t end = *offset;
        while (start > 0 && is_word(text[start - 1])) --start;
        while (end < text.size() && is_word(text[end])) ++end;
        OpenFiles files = open_files_;
        files[*path] = text.substr(0, start) + kCompletionName + text.substr(end);

        SourceMap sources;
        Diagnostics diag(sources);
        Program program;
        std::string error;
        bool loaded = check_program(*path, files, sources, diag, program, error);
        diag.take();

        std::vector<Completion> items = std::move(program.completions);
        if (!loaded || !program.completion_found) {
            items.clear();
            for (std::string_view kw : keyword_names()) items.push_back({std::string(kw), Completion::Kind::Keyword, {}});
        }
        // 같은 이름은 먼저 넣은 것(안쪽 변수가 바깥 선언보다 앞)만 남기고 이름 순으로 보낸다
        std::stable_sort(items.begin(), items.end(),
                         [](const Completion& a, const Completion& b) { return a.label < b.label; });
        Value list = Value::array();
        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0 && items[i].label == items[i - 1].label) continue;
            Value item = Value::object().set("label", items[i].label).set("kind", completion_kind(items[i].kind));
            if (!items[i].detail.empty()) item.set("detail", items[i].detail);
            list.push(std::move(item));
        }
        return list;
    }

    static int completion_kind(Completion::Kind kind) {
        // LSP CompletionItemKind 번호
        switch (kind) {
            case Completion::Kind::Variable: return 6;
            case Completion::Kind::Function: return 3;
            case Completion::Kind::Method: return 2;
            case Completion::Kind::Field: return 5;
            case Completion::Kind::Struct: return 22;
            case Completion::Kind::Enum: return 13;
            case Completion::Kind::Trait: return 8;  // Interface
            case Completion::Kind::Variant: return 20;  // EnumMember
            case Completion::Kind::Module: return 9;
            case Completion::Kind::TypeParam: return 25;
            case Completion::Kind::Type: return 7;  // Class
            case Completion::Kind::Keyword: return 14;
        }
        return 1;
    }

    // 닫은 파일과 그 파일을 검사해서 메시지를 보낸 다른 파일의 메시지를 지운다
    void clear(const std::string& uri) {
        publish(uri, Value::array());
        auto it = published_.find(uri);
        if (it == published_.end()) return;
        for (const std::string& other : it->second) publish(other, Value::array());
        published_.erase(it);
    }

    static void publish(const std::string& uri, Value diagnostics) {
        notify("textDocument/publishDiagnostics",
               Value::object().set("uri", uri).set("diagnostics", std::move(diagnostics)));
    }

    bool shutdown_ = false;
    OpenFiles open_files_;
    // 시작 파일 URI → 그 파일을 검사해서 메시지를 보낸 다른 파일의 URI
    std::map<std::string, std::set<std::string>> published_;
};

}  // namespace

int run_lsp() { return Server().run(); }

}  // namespace qy
