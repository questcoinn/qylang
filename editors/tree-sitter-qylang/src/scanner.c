// qylang의 줄바꿈 규칙. 컴파일러 렉서(src/lexer.cpp)와 같은 결과를 내도록 한다.
//
// 줄바꿈은 그 자리에서 문장이 끝날 수 있을 때만 _newline 토큰이 된다. 파서가 _newline을 받을 수 있는지
// (valid_symbols)로 판단하므로, 연산자나 쉼표로 끝난 줄과 ( ) [ ] 안의 줄바꿈은 그냥 공백이 된다.
// 예외로 다음 줄이 else나 impl {로 시작하면 앞 문장을 끝내지 않는다. 뒤에 {가 없는 impl은 붙은 impl 블록이 아니므로 끝낸다.

#include "tree_sitter/parser.h"

#include <stdbool.h>

enum TokenType { NEWLINE, ERROR_SENTINEL };

void *tree_sitter_qylang_external_scanner_create(void) { return NULL; }
void tree_sitter_qylang_external_scanner_destroy(void *payload) { (void)payload; }
unsigned tree_sitter_qylang_external_scanner_serialize(void *payload, char *buffer) {
    (void)payload;
    (void)buffer;
    return 0;
}
void tree_sitter_qylang_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
    (void)payload;
    (void)buffer;
    (void)length;
}

static bool is_ident_char(int32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// 다음 낱말이 word인지 본다. 읽은 만큼 lexer를 옮긴다 (mark_end 뒤라 토큰에는 들어가지 않는다)
static bool next_word_is(TSLexer *lexer, const char *word) {
    for (const char *p = word; *p; p++) {
        if (lexer->lookahead != *p) return false;
        lexer->advance(lexer, false);
    }
    return !is_ident_char(lexer->lookahead);
}

bool tree_sitter_qylang_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
    (void)payload;
    // 에러 복구 중에는 모든 토큰이 유효하다고 온다. 그때는 줄바꿈을 공백으로 둔다
    if (valid_symbols[ERROR_SENTINEL] || !valid_symbols[NEWLINE]) return false;

    while (lexer->lookahead == ' ' || lexer->lookahead == '\t' || lexer->lookahead == '\r') {
        lexer->advance(lexer, true);
    }
    if (lexer->lookahead != '\n') return false;

    lexer->advance(lexer, false);
    lexer->mark_end(lexer);
    lexer->result_symbol = NEWLINE;

    // 다음 줄의 첫 낱말을 본다
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t' || lexer->lookahead == '\r' || lexer->lookahead == '\n') {
        lexer->advance(lexer, false);
    }
    if (lexer->lookahead == 'e') return !next_word_is(lexer, "else");
    if (lexer->lookahead == 'i' && next_word_is(lexer, "impl")) {
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t' || lexer->lookahead == '\r' || lexer->lookahead == '\n') {
            lexer->advance(lexer, false);
        }
        return lexer->lookahead != '{';
    }
    return true;
}
