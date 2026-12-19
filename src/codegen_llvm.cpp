// IR → LLVM IR → 오브젝트 파일. 값 표현과 런타임 호출 규칙 (docs/internals/llvm.md)

#include "codegen_llvm.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <tuple>

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

namespace qy {

namespace {

// 블록이 분기나 return으로 끝났는가. LLVM 23부터 getTerminator()는 끝나지 않은 블록에서
// nullptr를 돌려주지 않고 assert로 멈추므로 마지막 명령을 직접 본다
bool terminated(const llvm::BasicBlock* bb) { return !bb->empty() && bb->back().isTerminator(); }

// 링크 이름에 쓸 수 있는 글자만 남긴다 (qyf3_fib처럼 qylang 이름이 보이면 프로파일러에서 알아보기 쉽다)
std::string ident(const std::string& s) {
    std::string out;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
            out.push_back(c);
        } else if (!out.empty() && out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

class LGen {
public:
    LGen(const ir::Program& prog, llvm::Module& m, bool debug)
        : prog_(prog), m_(m), ctx_(m.getContext()), b_(ctx_), tt_(type_table()), dl_(m.getDataLayout()) {
        ptr_ = b_.getPtrTy();
        i64_ = b_.getInt64Ty();
        i32_ = b_.getInt32Ty();
        i8_ = b_.getInt8Ty();
        i1_ = b_.getInt1Ty();
        str_ty_ = llvm::StructType::create(ctx_, {ptr_, i64_}, "qy_str");
        arr_ty_ = llvm::StructType::create(ctx_, {ptr_, i64_, i64_}, "qy_arr");
        fn_ty_ = llvm::StructType::create(ctx_, {ptr_, ptr_}, "qy_fn");
        loc_ty_ = llvm::StructType::create(ctx_, {ptr_, i32_, i32_}, "qy_loc");
        caller_ = new llvm::GlobalVariable(m_, loc_ty_, false, llvm::GlobalValue::ExternalLinkage, nullptr,
                                           "qy_caller");
        if (debug) {
            start_debug_info();
            frame_ty_ = llvm::StructType::create(ctx_, {ptr_, ptr_}, "qy_frame");
            trace_ = new llvm::GlobalVariable(m_, llvm::ArrayType::get(frame_ty_, kTraceCap), false,
                                              llvm::GlobalValue::ExternalLinkage, nullptr, "qy_trace");
            trace_depth_ = new llvm::GlobalVariable(m_, i64_, false, llvm::GlobalValue::ExternalLinkage, nullptr,
                                                    "qy_trace_depth");
        }
    }

    void run() {
        for (size_t i = 0; i < prog_.fns.size(); ++i) fns_.push_back(declare_fn(i));
        for (size_t i = 0; i < prog_.fns.size(); ++i) define_fn(i);
        if (di_) di_->finalize();
    }

private:
    // ---- 디버그 정보 (docs/internals/llvm.md#디버그-정보) ----

    void start_debug_info() {
        m_.addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
        m_.addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
        di_ = std::make_unique<llvm::DIBuilder>(m_);
        cwd_ = std::filesystem::current_path().string();
        for (const std::string& path : prog_.files) di_files_.push_back(di_->createFile(path, cwd_));
        // gdb가 식을 C 문법으로 읽도록 C로 표시한다
        llvm::DIFile* main_file =
            prog_.fns.empty() ? di_->createFile("qylang", cwd_) : di_files_.at(prog_.fns[prog_.main_fn].loc.file);
        cu_ = di_->createCompileUnit(llvm::dwarf::DW_LANG_C11, main_file, "qylang", false, "", 0, "",
                                     llvm::DICompileUnit::FullDebug, 0, true, false,
                                     llvm::DICompileUnit::DebugNameTableKind::None);
    }

    llvm::DIFile* di_file(uint32_t file) { return di_files_.at(file); }

    // ---- 패닉의 호출 경로 (-g 빌드, docs/internals/runtime.md#패닉) ----

    // 지금 함수가 호출 경로에 프레임을 쌓는가. 표준 라이브러리 함수는 패닉 위치처럼 경로에서도 숨긴다
    bool tracing() const { return trace_ && !fn_->is_std; }

    // 깊이 d의 칸. 칸 수를 넘으면 마지막 칸을 함께 쓴다
    llvm::Value* frame_at(llvm::Value* d) {
        llvm::Value* last = llvm::ConstantInt::get(i64_, kTraceCap - 1);
        llvm::Value* i = b_.CreateSelect(b_.CreateICmpULT(d, last), d, last);
        return b_.CreateInBoundsGEP(trace_->getValueType(), trace_, {llvm::ConstantInt::get(i64_, 0), i});
    }

    // 함수에 들어올 때: 새 칸에 함수 이름을 쓰고 깊이를 늘린다
    void trace_push(const ir::Function& fn) {
        llvm::Value* d = b_.CreateLoad(i64_, trace_depth_);
        llvm::Value* frame = frame_at(d);
        b_.CreateStore(cstr(fn.name), b_.CreateStructGEP(frame_ty_, frame, 0));
        b_.CreateStore(llvm::Constant::getNullValue(ptr_), b_.CreateStructGEP(frame_ty_, frame, 1));
        b_.CreateStore(b_.CreateAdd(d, llvm::ConstantInt::get(i64_, 1)), trace_depth_);
    }

    // 다른 함수를 부르기 전: 지금 칸에 부르는 위치를 쓴다
    void trace_call_site() {
        if (!tracing()) return;
        llvm::Value* d = b_.CreateLoad(i64_, trace_depth_);
        llvm::Value* frame = frame_at(b_.CreateSub(d, llvm::ConstantInt::get(i64_, 1)));
        b_.CreateStore(loc(stmt_loc_), b_.CreateStructGEP(frame_ty_, frame, 1));
    }

    // 함수에서 돌아가기 전: 깊이를 줄인다
    void trace_pop() {
        if (!tracing()) return;
        llvm::Value* d = b_.CreateLoad(i64_, trace_depth_);
        b_.CreateStore(b_.CreateSub(d, llvm::ConstantInt::get(i64_, 1)), trace_depth_);
    }

    // 지금 함수 안의 위치. 줄이 0이면(위치를 모르면) 바꾸지 않는다
    void set_loc(ir::SrcLoc l) {
        if (!sp_ || l.line == 0) return;
        b_.SetCurrentDebugLocation(llvm::DILocation::get(ctx_, l.line, l.col, sp_));
    }

    uint64_t bits(llvm::Type* t) { return dl_.getTypeAllocSizeInBits(t); }
    uint32_t align_bits(llvm::Type* t) { return static_cast<uint32_t>(dl_.getABITypeAlign(t).value() * 8); }

    llvm::DIType* di_basic(const char* name, uint64_t size, unsigned encoding) {
        auto it = di_basics_.find(name);
        if (it != di_basics_.end()) return it->second;
        return di_basics_[name] = di_->createBasicType(name, size, encoding);
    }

    // 구조체 모양의 디버그 타입. 자기 자신을 담는 타입이 있으므로 먼저 빈 구조체를 캐시에 넣고 필드를 채운다
    using Member = std::tuple<std::string, llvm::DIType*>;
    llvm::DIType* di_struct(Type t, const std::string& name, llvm::StructType* lt,
                            const std::function<std::vector<Member>()>& members) {
        llvm::DICompositeType* ct = di_->createStructType(cu_, name, cu_->getFile(), 0, bits(lt), align_bits(lt),
                                                          llvm::DINode::FlagZero, nullptr, nullptr);
        di_types_[t] = ct;
        const llvm::StructLayout* layout = dl_.getStructLayout(lt);
        std::vector<llvm::Metadata*> elems;
        std::vector<Member> ms = members();
        for (size_t i = 0; i < ms.size(); ++i) {
            llvm::Type* et = lt->getElementType(static_cast<unsigned>(i));
            elems.push_back(di_->createMemberType(ct, std::get<0>(ms[i]), cu_->getFile(), 0, bits(et), align_bits(et),
                                                  layout->getElementOffsetInBits(static_cast<unsigned>(i)),
                                                  llvm::DINode::FlagZero, std::get<1>(ms[i])));
        }
        di_->replaceArrays(ct, di_->getOrCreateArray(elems));
        return ct;
    }

    llvm::DIType* di_type(Type t) {
        auto it = di_types_.find(t);
        if (it != di_types_.end()) return it->second;
        namespace dw = llvm::dwarf;
        llvm::DIType* i64 = di_basic("int", 64, dw::DW_ATE_signed);
        switch (t.kind) {
            case Type::Kind::Int: return i64;
            case Type::Kind::I8:
            case Type::Kind::I16:
            case Type::Kind::I32:
            case Type::Kind::U8:
            case Type::Kind::U16:
            case Type::Kind::U32:
            case Type::Kind::U64:
                return di_basic(type_name(t).c_str(), static_cast<uint64_t>(t.bits()),
                                t.is_signed() ? dw::DW_ATE_signed : dw::DW_ATE_unsigned);
            case Type::Kind::F32: return di_basic("f32", 32, dw::DW_ATE_float);
            case Type::Kind::F64: return di_basic("f64", 64, dw::DW_ATE_float);
            case Type::Kind::Bool: return di_basic("bool", 8, dw::DW_ATE_boolean);
            case Type::Kind::Str: {
                llvm::DIType* bytes = di_->createPointerType(di_basic("char", 8, dw::DW_ATE_unsigned_char), 64);
                return di_struct(t, "str", str_ty_, [&] { return std::vector<Member>{{"ptr", bytes}, {"len", i64}}; });
            }
            case Type::Kind::Fn: {
                llvm::DIType* p = di_->createPointerType(nullptr, 64);
                return di_struct(t, type_name(t), fn_ty_, [&] { return std::vector<Member>{{"fn", p}, {"env", p}}; });
            }
            case Type::Kind::Array:
                return di_struct(t, type_name(t), arr_ty_, [&] {
                    llvm::DIType* data = di_->createPointerType(di_type(tt_.elem(t)), 64);
                    return std::vector<Member>{{"data", data}, {"len", i64}, {"cap", i64}};
                });
            case Type::Kind::Struct:
                return di_struct(t, type_name(t), struct_ty(t), [&] {
                    std::vector<Member> ms;
                    const StructDef& def = tt_.sdef(t);
                    for (size_t i = 0; i < def.fields.size(); ++i) {
                        ms.emplace_back(def.fields[i].name, di_type(tt_.field_type(t, static_cast<int>(i))));
                    }
                    if (ms.empty()) ms.emplace_back("_", di_basic("()", 8, dw::DW_ATE_unsigned));
                    return ms;
                });
            case Type::Kind::Enum: {
                // 태그는 변형 이름으로 보이게 한다. 변형 값은 바이트로만 보인다
                const EnumDef& def = tt_.edef(t);
                std::vector<llvm::Metadata*> names;
                for (size_t v = 0; v < def.variants.size(); ++v) {
                    names.push_back(di_->createEnumerator(def.variants[v].name, v));
                }
                llvm::DIType* tag = di_->createEnumerationType(cu_, type_name(t) + ".tag", cu_->getFile(), 0, 32, 32,
                                                               di_->getOrCreateArray(names),
                                                               di_basic("i32", 32, dw::DW_ATE_signed));
                llvm::StructType* lt = enum_ty(t);
                return di_struct(t, type_name(t), lt, [&] {
                    std::vector<Member> ms{{"tag", tag}};
                    if (lt->getNumElements() > 1) {
                        llvm::DIType* u64 = di_basic("u64", 64, dw::DW_ATE_unsigned);
                        llvm::Type* p = lt->getElementType(1);
                        ms.emplace_back("payload", p->isPointerTy()
                                                       ? static_cast<llvm::DIType*>(di_->createPointerType(u64, 64))
                                                       : di_->createArrayType(bits(p), 64, u64,
                                                                              di_->getOrCreateArray({di_->getOrCreateSubrange(0, p->getArrayNumElements())})));
                    }
                    return ms;
                });
            }
            default: return di_basic("()", 8, dw::DW_ATE_unsigned);
        }
    }

    // 함수와 이름 있는 지역 변수의 디버그 정보. 지역 변수는 모두 함수 전체에서 보인다
    void debug_function(const ir::Function& fn, llvm::Function* f) {
        llvm::DIFile* file = di_file(fn.loc.file);
        std::vector<llvm::Metadata*> sig{no_value(fn.ret) ? nullptr : di_type(fn.ret)};
        for (int i = 0; i < fn.num_params; ++i) {
            llvm::DIType* t = di_type(fn.locals[i].type);
            sig.push_back(fn.locals[i].is_ref ? di_->createPointerType(t, 64) : t);  // mut self는 주소로 받는다
        }
        auto flags = llvm::DISubprogram::SPFlagDefinition;
        if (f->hasLocalLinkage()) flags |= llvm::DISubprogram::SPFlagLocalToUnit;
        // C 언어로 표시한 단위에 링크 이름을 주면 gdb가 그 이름(qyf3_fib)으로 함수를 찾는다. qylang 이름만 준다
        sp_ = di_->createFunction(file, fn.name, "", file, fn.loc.line,
                                  di_->createSubroutineType(di_->getOrCreateTypeArray(sig)), fn.loc.line,
                                  llvm::DINode::FlagPrototyped, flags);
        f->setSubprogram(sp_);
        // 지역 변수를 준비하는 명령에는 줄을 달지 않는다. 그래야 gdb가 함수 중단점을 첫 문장에 건다
        no_loc();
    }

    void debug_local(const ir::Function& fn, size_t i, llvm::Value* addr) {
        const ir::LocalInfo& info = fn.locals[i];
        if (!sp_ || info.name.empty()) return;
        llvm::DIFile* file = di_file(fn.loc.file);
        llvm::DILocalVariable* var =
            info.is_param ? di_->createParameterVariable(sp_, info.name, static_cast<unsigned>(i) + 1, file,
                                                         fn.loc.line, di_type(info.type), true)
                          : di_->createAutoVariable(sp_, info.name, file, fn.loc.line, di_type(info.type), true);
        di_->insertDeclare(addr, var, di_->createExpression(),
                           llvm::DILocation::get(ctx_, fn.loc.line, fn.loc.col, sp_), b_.GetInsertBlock());
    }

    // 깊은 복사·비교 함수처럼 qylang 소스에 없는 함수에는 위치를 달지 않는다
    void no_loc() { b_.SetCurrentDebugLocation(llvm::DebugLoc()); }

    // ---- 타입 ----

    // ()와 !는 값이 없다. 이런 함수는 void를 돌려준다
    static bool no_value(Type t) { return t == Type::Unit || t == Type::Never; }

    llvm::Type* ty(Type t) {
        switch (t.kind) {
            case Type::Kind::Int: return i64_;
            case Type::Kind::I8:
            case Type::Kind::I16:
            case Type::Kind::I32:
            case Type::Kind::U8:
            case Type::Kind::U16:
            case Type::Kind::U32:
            case Type::Kind::U64: return b_.getIntNTy(static_cast<unsigned>(t.bits()));
            case Type::Kind::F32: return b_.getFloatTy();
            case Type::Kind::F64: return b_.getDoubleTy();
            case Type::Kind::Bool: return i1_;
            case Type::Kind::Str: return str_ty_;
            case Type::Kind::Array: return arr_ty_;
            case Type::Kind::Fn: return fn_ty_;
            case Type::Kind::Struct: return struct_ty(t);
            case Type::Kind::Enum: return enum_ty(t);
            default: return i8_;  // () 와 값이 없는 타입은 자리만 차지한다
        }
    }

    llvm::StructType* struct_ty(Type t) {
        auto it = adts_.find(t);
        if (it != adts_.end()) return it->second;
        const StructDef& def = tt_.sdef(t);
        auto* st = llvm::StructType::create(ctx_, "qys" + std::to_string(t.id) + "_" + ident(def.name));
        adts_[t] = st;
        std::vector<llvm::Type*> fields;
        for (size_t i = 0; i < def.fields.size(); ++i) fields.push_back(ty(tt_.field_type(t, static_cast<int>(i))));
        if (fields.empty()) fields.push_back(i8_);
        st->setBody(fields);
        return st;
    }

    // 변형 값들을 담는 구조체. 값이 없는 변형이면 nullptr
    llvm::StructType* payload_ty(Type e, int v) {
        std::vector<Type> payload = tt_.payload_types(e, v);
        if (payload.empty()) return nullptr;
        std::vector<llvm::Type*> fields;
        for (Type p : payload) fields.push_back(ty(p));
        return llvm::StructType::get(ctx_, fields);
    }

    // 힙에 두는 열거형은 {i32 tag, ptr}, 나머지는 {i32 tag, [n x i64] 변형 값 자리} (D6)
    llvm::StructType* enum_ty(Type e) {
        auto it = adts_.find(e);
        if (it != adts_.end()) return it->second;
        auto* st = llvm::StructType::create(ctx_, "qye" + std::to_string(e.id) + "_" + ident(tt_.edef(e).name));
        adts_[e] = st;
        if (tt_.enum_boxed(e)) {
            st->setBody({i32_, ptr_});
            return st;
        }
        uint64_t max_size = 0;
        for (size_t v = 0; v < tt_.edef(e).variants.size(); ++v) {
            if (llvm::StructType* p = payload_ty(e, static_cast<int>(v))) {
                max_size = std::max<uint64_t>(max_size, dl_.getTypeAllocSize(p).getFixedValue());
            }
        }
        if (max_size == 0) {
            st->setBody({i32_});
        } else {
            st->setBody({i32_, llvm::ArrayType::get(i64_, (max_size + 7) / 8)});
        }
        return st;
    }

    llvm::Constant* size_of(Type t) {
        return llvm::ConstantInt::get(i64_, dl_.getTypeAllocSize(ty(t)).getFixedValue());
    }

    // ---- 상수와 런타임 ----

    // qy_alloc(크기)이 0으로 채운 새 메모리를 돌려주는 할당 함수라고 LLVM에 알린다. 그러면 LLVM이 결과를
    // 쓰는 곳이 저장뿐인 할당을 지운다. 바깥 값을 잡는 익명 함수를 부르는 쪽에 펼쳤을 때 환경 할당이 이렇게 없어진다
    void mark_gc_alloc(llvm::Function* fn) {
        if (fn->hasFnAttribute(llvm::Attribute::AllocKind)) return;
        fn->addFnAttr(llvm::Attribute::getWithAllocKind(ctx_, llvm::AllocFnKind::Alloc | llvm::AllocFnKind::Zeroed));
        fn->addFnAttr("alloc-family", "qy_gc");
        fn->addFnAttr(llvm::Attribute::getWithAllocSizeArgs(ctx_, 0, std::nullopt));
        fn->addFnAttr(llvm::Attribute::NoUnwind);
        fn->addFnAttr(llvm::Attribute::WillReturn);
        fn->addRetAttr(llvm::Attribute::NoAlias);
    }

    llvm::FunctionCallee rt(const char* name, llvm::Type* ret, std::vector<llvm::Type*> params,
                            bool noreturn = false) {
        llvm::FunctionCallee f = m_.getOrInsertFunction(name, llvm::FunctionType::get(ret, params, false));
        auto* decl = llvm::dyn_cast<llvm::Function>(f.getCallee());
        if (decl && std::string_view(name) == "qy_alloc") mark_gc_alloc(decl);
        if (noreturn) {
            if (auto* fn = llvm::dyn_cast<llvm::Function>(f.getCallee())) {
                fn->setDoesNotReturn();
                fn->addFnAttr(llvm::Attribute::Cold);
            }
        }
        return f;
    }

    llvm::Constant* cstr(const std::string& s) {
        auto it = cstrs_.find(s);
        if (it != cstrs_.end()) return it->second;
        llvm::GlobalVariable* gv = b_.CreateGlobalString(s, ".str", 0, &m_);
        gv->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
        cstrs_[s] = gv;
        return gv;
    }

    llvm::Constant* str_const(const std::string& s) {
        return llvm::ConstantStruct::get(str_ty_, {cstr(s), llvm::ConstantInt::get(i64_, s.size())});
    }

    // 패닉 위치. 런타임에는 주소로 넘긴다
    llvm::Constant* loc(ir::SrcLoc l) {
        auto key = std::make_tuple(l.file, l.line, l.col);
        auto it = locs_.find(key);
        if (it != locs_.end()) return it->second;
        llvm::Constant* init = llvm::ConstantStruct::get(
            loc_ty_, {cstr(prog_.files[l.file]), llvm::ConstantInt::get(i32_, l.line), llvm::ConstantInt::get(i32_, l.col)});
        auto* gv = new llvm::GlobalVariable(m_, loc_ty_, true, llvm::GlobalValue::PrivateLinkage, init, ".loc");
        locs_[key] = gv;
        return gv;
    }

    // 지금 함수의 맨 앞 블록에 지역 변수 자리를 만든다
    llvm::AllocaInst* slot(llvm::Type* t) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        llvm::IRBuilder<> eb(&f->getEntryBlock(), f->getEntryBlock().begin());
        return eb.CreateAlloca(t);
    }

    // 값을 지역 변수 자리에 넣고 주소를 돌려준다 (런타임 함수는 구조체를 주소로 받는다)
    llvm::Value* spill(llvm::Value* v) {
        llvm::AllocaInst* a = slot(v->getType());
        b_.CreateStore(v, a);
        return a;
    }

    // 값을 want 타입에 맞춘다. () 자리에 넘긴 0이나 i1/i64 차이를 메운다
    llvm::Value* coerce(llvm::Value* v, llvm::Type* want) {
        if (!v) return llvm::Constant::getNullValue(want);
        if (v->getType() == want) return v;
        if (v->getType()->isIntegerTy() && want->isIntegerTy()) return b_.CreateIntCast(v, want, false);
        return v;
    }

    llvm::Value* truthy(llvm::Value* i64v) { return b_.CreateICmpNE(i64v, llvm::ConstantInt::get(i64_, 0)); }

    // 실행이 끊긴 뒤(break, return, panic)의 문장을 담을 블록
    void start_dead_block() {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        b_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "dead", f));
    }

    // ---- 함수 ----

    llvm::Function* declare_fn(size_t index) {
        const ir::Function& fn = prog_.fns[index];
        std::vector<llvm::Type*> params;
        if (fn.takes_env) params.push_back(ptr_);  // 익명 함수는 환경 포인터를 먼저 받는다
        for (int i = 0; i < fn.num_params; ++i) {
            const ir::LocalInfo& p = fn.locals[i];
            params.push_back(p.is_ref ? ptr_ : ty(p.type));
        }
        llvm::Type* ret = no_value(fn.ret) ? b_.getVoidTy() : ty(fn.ret);
        bool is_main = static_cast<int>(index) == prog_.main_fn;
        std::string name = is_main ? "qy_main" : "qyf" + std::to_string(index) + "_" + ident(fn.name);
        llvm::Function* f = llvm::Function::Create(
            llvm::FunctionType::get(ret, params, false),
            is_main ? llvm::GlobalValue::ExternalLinkage : llvm::GlobalValue::InternalLinkage, name, m_);
        if (fn.ret == Type::Never) f->setDoesNotReturn();
        return f;
    }

    void define_fn(size_t index) {
        const ir::Function& fn = prog_.fns[index];
        fn_ = &fn;
        llvm::Function* f = fns_[index];
        b_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "entry", f));
        if (di_) debug_function(fn, f);
        locals_.assign(fn.locals.size(), nullptr);
        unsigned first_arg = fn.takes_env ? 1 : 0;
        for (size_t i = 0; i < fn.locals.size(); ++i) {
            const ir::LocalInfo& info = fn.locals[i];
            auto arg = static_cast<unsigned>(first_arg + i);
            if (info.is_param && info.is_ref) {
                locals_[i] = f->getArg(arg);
                if (di_) debug_local(fn, i, locals_[i]);
                continue;
            }
            llvm::Type* t = ty(info.type);
            llvm::AllocaInst* a = b_.CreateAlloca(t, nullptr, info.name);
            locals_[i] = a;
            if (di_) debug_local(fn, i, a);
            b_.CreateStore(info.is_param ? static_cast<llvm::Value*>(f->getArg(arg)) : llvm::Constant::getNullValue(t), a);
        }
        // 환경에 담아 둔 잡은 값을 변수로 옮긴다
        if (!fn.env.empty()) {
            llvm::StructType* et = env_ty(fn.env, fn);
            for (size_t k = 0; k < fn.env.size(); ++k) {
                llvm::Value* p = b_.CreateStructGEP(et, f->getArg(0), static_cast<unsigned>(k));
                b_.CreateStore(b_.CreateLoad(et->getElementType(static_cast<unsigned>(k)), p), locals_[fn.env[k]]);
            }
        }
        if (tracing()) trace_push(fn);
        emit_block(fn.body);
        if (!terminated(b_.GetInsertBlock())) {
            if (fn.ret == Type::Never) {
                b_.CreateUnreachable();
            } else {
                trace_pop();
                if (fn.ret == Type::Unit) {
                    b_.CreateRetVoid();
                } else {
                    b_.CreateRet(llvm::Constant::getNullValue(ty(fn.ret)));
                }
            }
        }
        if (di_) {
            di_->finalizeSubprogram(sp_);
            sp_ = nullptr;
            no_loc();
        }
    }

    // ---- 값과 저장 위치 ----

    llvm::Value* val(const ir::Value& v) {
        if (auto* c = std::get_if<ir::ConstInt>(&v)) {
            auto bits = static_cast<uint64_t>(c->value);
            if (c->type.bits() < 64) bits &= (uint64_t{1} << c->type.bits()) - 1;  // 2의 보수 비트를 타입 크기로 자른다
            return llvm::ConstantInt::get(ty(c->type), bits, false);
        }
        if (auto* c = std::get_if<ir::ConstFloat>(&v)) return llvm::ConstantFP::get(ty(c->type), c->value);
        if (auto* c = std::get_if<ir::ConstBool>(&v)) return llvm::ConstantInt::get(i1_, c->value);
        if (auto* c = std::get_if<ir::ConstStr>(&v)) return str_const(c->bytes);
        ir::LocalId id = std::get<ir::Local>(v).id;
        return b_.CreateLoad(ty(fn_->locals[id].type), locals_[id]);
    }

    // 변형 v의 값 구조체 주소. addr는 열거형 값의 주소다
    llvm::Value* payload_addr(Type e, llvm::Value* addr) {
        llvm::Value* p = b_.CreateStructGEP(enum_ty(e), addr, 1);
        return tt_.enum_boxed(e) ? b_.CreateLoad(ptr_, p) : p;
    }

    std::pair<llvm::Value*, Type> place(const ir::Place& p) {
        llvm::Value* a = locals_[p.base];
        Type t = fn_->locals[p.base].type;
        for (const ir::Proj& proj : p.projs) {
            if (auto* f = std::get_if<ir::ProjField>(&proj)) {
                a = b_.CreateStructGEP(ty(t), a, static_cast<unsigned>(f->index));
                t = tt_.field_type(t, f->index);
            } else if (auto* v = std::get_if<ir::ProjVariant>(&proj)) {
                a = b_.CreateStructGEP(payload_ty(t, v->variant), payload_addr(t, a), static_cast<unsigned>(v->index));
                t = tt_.payload_types(t, v->variant)[v->index];
            } else {
                const auto& ix = std::get<ir::ProjIndex>(proj);
                Type elem = tt_.elem(t);
                a = index_addr(a, elem, val(ix.index), ix.loc);
                t = elem;
            }
        }
        return {a, t};
    }

    // arr[i]의 주소. 범위 검사를 런타임 호출 없이 만들고, 벗어났을 때만 패닉 함수를 부른다
    llvm::Value* index_addr(llvm::Value* arr_addr, Type elem, llvm::Value* i, ir::SrcLoc at) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        llvm::Value* len = b_.CreateLoad(i64_, b_.CreateStructGEP(arr_ty_, arr_addr, 1));
        auto* bad = llvm::BasicBlock::Create(ctx_, "index.bad", f);
        auto* ok = llvm::BasicBlock::Create(ctx_, "index.ok", f);
        // 부호 없이 비교하면 음수 인덱스도 함께 걸러진다
        b_.CreateCondBr(b_.CreateICmpULT(i, len), ok, bad, llvm::MDBuilder(ctx_).createLikelyBranchWeights());
        b_.SetInsertPoint(bad);
        b_.CreateCall(rt("qyl_panic_index", b_.getVoidTy(), {ptr_, i64_, i64_}, true), {loc(at), i, len});
        b_.CreateUnreachable();
        b_.SetInsertPoint(ok);
        llvm::Value* data = b_.CreateLoad(ptr_, b_.CreateStructGEP(arr_ty_, arr_addr, 0));
        return b_.CreateInBoundsGEP(ty(elem), data, i);
    }

    // cond가 거짓이면 panic(args)을 부르고 멈춘다. 참인 쪽을 흔한 길로 표시한다
    void check_or_panic(llvm::Value* cond, const char* panic, std::vector<llvm::Type*> params,
                        std::vector<llvm::Value*> args, const char* label) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        auto* bad = llvm::BasicBlock::Create(ctx_, std::string(label) + ".bad", f);
        auto* ok = llvm::BasicBlock::Create(ctx_, std::string(label) + ".ok", f);
        b_.CreateCondBr(cond, ok, bad, llvm::MDBuilder(ctx_).createLikelyBranchWeights());
        b_.SetInsertPoint(bad);
        b_.CreateCall(rt(panic, b_.getVoidTy(), std::move(params), true), args);
        b_.CreateUnreachable();
        b_.SetInsertPoint(ok);
    }

    // s.byte_at(i): 배열 인덱스처럼 런타임 호출 없이 만든다. LLVM이 반복문 안에서 함께 최적화할 수 있다
    llvm::Value* str_byte_at(llvm::Value* s, llvm::Value* i, ir::SrcLoc at) {
        llvm::Value* data = b_.CreateExtractValue(s, 0);
        llvm::Value* len = b_.CreateExtractValue(s, 1);
        // 부호 없이 비교하면 음수 인덱스도 함께 걸러진다
        check_or_panic(b_.CreateICmpULT(i, len), "qyl_panic_index", {ptr_, i64_, i64_}, {loc(at), i, len}, "byte_at");
        llvm::Value* byte = b_.CreateLoad(b_.getInt8Ty(), b_.CreateInBoundsGEP(b_.getInt8Ty(), data, i));
        return b_.CreateZExt(byte, i64_);
    }

    // x가 UTF-8 글자 경계인가: 0, 길이, 또는 그 바이트가 이어지는 바이트(10xxxxxx)가 아니다.
    // 바이트는 0 < x < 길이일 때만 읽는다(빈 문자열의 포인터는 null일 수 있다)
    llvm::Value* utf8_boundary(llvm::Value* data, llvm::Value* len, llvm::Value* x) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        llvm::BasicBlock* pre = b_.GetInsertBlock();
        auto* inner = llvm::BasicBlock::Create(ctx_, "boundary.inner", f);
        auto* done = llvm::BasicBlock::Create(ctx_, "boundary.done", f);
        llvm::Value* zero = llvm::ConstantInt::get(i64_, 0);
        llvm::Value* edge = b_.CreateOr(b_.CreateICmpEQ(x, zero), b_.CreateICmpEQ(x, len));
        b_.CreateCondBr(edge, done, inner);
        b_.SetInsertPoint(inner);
        llvm::Value* byte = b_.CreateLoad(b_.getInt8Ty(), b_.CreateInBoundsGEP(b_.getInt8Ty(), data, x));
        llvm::Value* cont = b_.CreateICmpEQ(b_.CreateAnd(byte, b_.getInt8(0xC0)), b_.getInt8(0x80));
        llvm::Value* ok = b_.CreateNot(cont);
        b_.CreateBr(done);
        b_.SetInsertPoint(done);
        llvm::PHINode* phi = b_.CreatePHI(i1_, 2);
        phi->addIncoming(b_.getTrue(), pre);
        phi->addIncoming(ok, inner);
        return phi;
    }

    // s.slice(a, b): 범위 검사, 글자 경계 검사, 결과(원래 문자열을 가리키는 {포인터, 길이})를 IR로 만든다
    llvm::Value* str_slice(llvm::Value* s, llvm::Value* a, llvm::Value* b, ir::SrcLoc at) {
        llvm::Value* data = b_.CreateExtractValue(s, 0);
        llvm::Value* len = b_.CreateExtractValue(s, 1);
        // 0 <= a <= b <= len. a가 음수면 부호 없이 보아 아주 큰 수라 a <= b에서 걸러진다(b <= len이므로)
        llvm::Value* in_range = b_.CreateAnd(b_.CreateICmpULE(a, b), b_.CreateICmpULE(b, len));
        check_or_panic(in_range, "qyl_panic_slice_range", {ptr_, i64_, i64_, i64_}, {loc(at), a, b, len}, "slice");
        llvm::Value* boundaries = b_.CreateAnd(utf8_boundary(data, len, a), utf8_boundary(data, len, b));
        check_or_panic(boundaries, "qyl_panic_slice_utf8", {ptr_, i64_, i64_}, {loc(at), a, b}, "slice.utf8");
        llvm::Value* out = llvm::PoisonValue::get(str_ty_);
        out = b_.CreateInsertValue(out, b_.CreateInBoundsGEP(b_.getInt8Ty(), data, a), 0);
        return b_.CreateInsertValue(out, b_.CreateSub(b, a), 1);
    }

    // 배열 원소마다 body(원소 주소)를 부른다. start번째 원소부터 돈다
    void for_each_elem(llvm::Value* arr_addr, Type elem, const std::function<void(llvm::Value*)>& body,
                       int64_t start = 0) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        llvm::Value* data = b_.CreateLoad(ptr_, b_.CreateStructGEP(arr_ty_, arr_addr, 0));
        llvm::Value* len = b_.CreateLoad(i64_, b_.CreateStructGEP(arr_ty_, arr_addr, 1));
        llvm::BasicBlock* pre = b_.GetInsertBlock();
        auto* head = llvm::BasicBlock::Create(ctx_, "each", f);
        auto* step = llvm::BasicBlock::Create(ctx_, "each.body", f);
        auto* done = llvm::BasicBlock::Create(ctx_, "each.done", f);
        b_.CreateBr(head);
        b_.SetInsertPoint(head);
        llvm::PHINode* i = b_.CreatePHI(i64_, 2);
        i->addIncoming(llvm::ConstantInt::get(i64_, start), pre);
        b_.CreateCondBr(b_.CreateICmpSLT(i, len), step, done);
        b_.SetInsertPoint(step);
        body(b_.CreateGEP(ty(elem), data, i));
        i->addIncoming(b_.CreateAdd(i, llvm::ConstantInt::get(i64_, 1)), b_.GetInsertBlock());
        b_.CreateBr(head);
        b_.SetInsertPoint(done);
    }

    // ---- 깊은 복사와 구조 비교 ----

    llvm::Value* copy(Type t, llvm::Value* v) { return b_.CreateCall(copy_fn(t), {v}); }

    llvm::Function* copy_fn(Type t) {
        auto it = copy_fns_.find(t);
        if (it != copy_fns_.end()) return it->second;
        llvm::Type* lt = ty(t);
        auto* f = llvm::Function::Create(llvm::FunctionType::get(lt, {lt}, false), llvm::GlobalValue::InternalLinkage,
                                         "qy_copy", m_);
        copy_fns_[t] = f;
        llvm::IRBuilderBase::InsertPointGuard guard(b_);
        b_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "entry", f));
        no_loc();
        llvm::Value* v = f->getArg(0);
        if (t.is_array()) {
            Type elem = tt_.elem(t);
            llvm::Value* out = slot(arr_ty_);
            b_.CreateCall(rt("qyl_arr_copy", b_.getVoidTy(), {ptr_, ptr_, i64_}), {out, spill(v), size_of(elem)});
            if (tt_.contains_array(elem)) {
                for_each_elem(out, elem, [&](llvm::Value* e) {
                    b_.CreateStore(copy(elem, b_.CreateLoad(ty(elem), e)), e);
                });
            }
            b_.CreateRet(b_.CreateLoad(arr_ty_, out));
        } else {
            const StructDef& def = tt_.sdef(t);
            for (size_t i = 0; i < def.fields.size(); ++i) {
                Type ft = tt_.field_type(t, static_cast<int>(i));
                if (!tt_.contains_array(ft)) continue;
                unsigned k = static_cast<unsigned>(i);
                v = b_.CreateInsertValue(v, copy(ft, b_.CreateExtractValue(v, k)), k);
            }
            b_.CreateRet(v);
        }
        return f;
    }

    llvm::Value* eq(Type t, llvm::Value* a, llvm::Value* b) {
        if (t.is_integer() || t == Type::Bool) return b_.CreateICmpEQ(a, b);
        if (t.is_float()) return b_.CreateFCmpOEQ(a, b);  // NaN == NaN은 거짓, != 는 참
        if (t == Type::Unit) return b_.getTrue();
        if (t == Type::Str) return str_eq(a, b);
        return b_.CreateCall(eq_fn(t), {a, b});
    }

    // 길이가 같고 0이 아닐 때만 memcmp를 부른다 (빈 문자열은 포인터가 null일 수 있다)
    llvm::Value* str_eq(llvm::Value* a, llvm::Value* b) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        llvm::Value* len = b_.CreateExtractValue(a, 1);
        llvm::BasicBlock* pre = b_.GetInsertBlock();
        auto* nonempty = llvm::BasicBlock::Create(ctx_, "streq.len", f);
        auto* cmp = llvm::BasicBlock::Create(ctx_, "streq.cmp", f);
        auto* done = llvm::BasicBlock::Create(ctx_, "streq.done", f);
        b_.CreateCondBr(b_.CreateICmpEQ(len, b_.CreateExtractValue(b, 1)), nonempty, done);
        b_.SetInsertPoint(nonempty);
        b_.CreateCondBr(b_.CreateICmpEQ(len, llvm::ConstantInt::get(i64_, 0)), done, cmp);
        b_.SetInsertPoint(cmp);
        llvm::Value* r = b_.CreateCall(rt("memcmp", i32_, {ptr_, ptr_, i64_}),
                                       {b_.CreateExtractValue(a, 0), b_.CreateExtractValue(b, 0), len});
        llvm::Value* same = b_.CreateICmpEQ(r, b_.getInt32(0));
        b_.CreateBr(done);
        b_.SetInsertPoint(done);
        llvm::PHINode* phi = b_.CreatePHI(i1_, 3);
        phi->addIncoming(b_.getFalse(), pre);
        phi->addIncoming(b_.getTrue(), nonempty);
        phi->addIncoming(same, cmp);
        return phi;
    }

    llvm::Function* eq_fn(Type t) {
        auto it = eq_fns_.find(t);
        if (it != eq_fns_.end()) return it->second;
        llvm::Type* lt = ty(t);
        auto* f = llvm::Function::Create(llvm::FunctionType::get(i1_, {lt, lt}, false),
                                         llvm::GlobalValue::InternalLinkage, "qy_eq", m_);
        eq_fns_[t] = f;
        llvm::IRBuilderBase::InsertPointGuard guard(b_);
        b_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "entry", f));
        no_loc();
        llvm::Value* a = f->getArg(0);
        llvm::Value* b = f->getArg(1);
        auto ret_false_unless = [&](llvm::Value* ok) {
            auto* no = llvm::BasicBlock::Create(ctx_, "ne", f);
            auto* next = llvm::BasicBlock::Create(ctx_, "next", f);
            b_.CreateCondBr(ok, next, no);
            b_.SetInsertPoint(no);
            b_.CreateRet(b_.getFalse());
            b_.SetInsertPoint(next);
        };
        if (t.is_array()) {
            Type elem = tt_.elem(t);
            ret_false_unless(b_.CreateICmpEQ(b_.CreateExtractValue(a, 1), b_.CreateExtractValue(b, 1)));
            llvm::Value* bdata = b_.CreateExtractValue(b, 0);
            llvm::Value* adata = b_.CreateExtractValue(a, 0);
            for_each_elem(spill(a), elem, [&](llvm::Value* pa) {
                llvm::Value* i = b_.CreatePtrDiff(ty(elem), pa, adata);
                llvm::Value* pb = b_.CreateGEP(ty(elem), bdata, i);
                ret_false_unless(eq(elem, b_.CreateLoad(ty(elem), pa), b_.CreateLoad(ty(elem), pb)));
            });
            b_.CreateRet(b_.getTrue());
        } else if (t.is_struct()) {
            llvm::Value* r = b_.getTrue();
            for (size_t i = 0; i < tt_.sdef(t).fields.size(); ++i) {
                unsigned k = static_cast<unsigned>(i);
                r = b_.CreateAnd(r, eq(tt_.field_type(t, static_cast<int>(i)), b_.CreateExtractValue(a, k),
                                       b_.CreateExtractValue(b, k)));
            }
            b_.CreateRet(r);
        } else {
            ret_false_unless(b_.CreateICmpEQ(b_.CreateExtractValue(a, 0), b_.CreateExtractValue(b, 0)));
            llvm::Value* pa = spill(a);
            llvm::Value* pb = spill(b);
            auto* other = llvm::BasicBlock::Create(ctx_, "same", f);
            llvm::SwitchInst* sw = b_.CreateSwitch(b_.CreateExtractValue(a, 0), other);
            for (size_t v = 0; v < tt_.edef(t).variants.size(); ++v) {
                llvm::StructType* pt = payload_ty(t, static_cast<int>(v));
                if (!pt) continue;
                auto* bb = llvm::BasicBlock::Create(ctx_, "variant", f);
                sw->addCase(b_.getInt32(static_cast<uint32_t>(v)), bb);
                b_.SetInsertPoint(bb);
                llvm::Value* xa = payload_addr(t, pa);
                llvm::Value* xb = payload_addr(t, pb);
                llvm::Value* r = b_.getTrue();
                std::vector<Type> payload = tt_.payload_types(t, static_cast<int>(v));
                for (size_t i = 0; i < payload.size(); ++i) {
                    llvm::Type* et = ty(payload[i]);
                    unsigned k = static_cast<unsigned>(i);
                    r = b_.CreateAnd(r, eq(payload[i], b_.CreateLoad(et, b_.CreateStructGEP(pt, xa, k)),
                                           b_.CreateLoad(et, b_.CreateStructGEP(pt, xb, k))));
                }
                b_.CreateRet(r);
            }
            b_.SetInsertPoint(other);
            b_.CreateRet(b_.getTrue());
        }
        return f;
    }

    // ---- 계산 ----

    llvm::Value* rvalue(const ir::Rvalue& rv) {
        if (auto* u = std::get_if<ir::Use>(&rv)) return val(u->value);
        if (auto* r = std::get_if<ir::Read>(&rv)) {
            auto [a, t] = place(r->place);
            return b_.CreateLoad(ty(t), a);
        }
        if (auto* c = std::get_if<ir::Copy>(&rv)) return copy(c->type, coerce(val(c->value), ty(c->type)));
        if (auto* u = std::get_if<ir::Unary>(&rv)) {
            llvm::Value* x = val(u->operand);
            if (u->op == ir::UnOp::Not) return b_.CreateNot(x);
            if (u->type.is_float()) return b_.CreateFNeg(x);
            llvm::Value* zero = llvm::ConstantInt::get(x->getType(), 0);
            if (u->checked) return checked_op(llvm::Intrinsic::ssub_with_overflow, zero, x, u->loc, "negation", u->type);
            return b_.CreateSub(zero, x);
        }
        if (auto* bin = std::get_if<ir::Binary>(&rv)) return binary(*bin);
        if (auto* c = std::get_if<ir::Call>(&rv)) return call(*c);
        if (auto* f = std::get_if<ir::FnValue>(&rv)) return fn_value(*f);
        if (auto* c = std::get_if<ir::CallValue>(&rv)) return call_value(*c);
        if (auto* in = std::get_if<ir::Intrinsic>(&rv)) return intrinsic(*in);
        if (auto* lit = std::get_if<ir::StructLit>(&rv)) {
            llvm::Type* st = ty(lit->type);
            llvm::Value* v = llvm::Constant::getNullValue(st);
            for (size_t i = 0; i < lit->fields.size(); ++i) {
                unsigned k = static_cast<unsigned>(i);
                v = b_.CreateInsertValue(v, coerce(val(lit->fields[i]), st->getStructElementType(k)), k);
            }
            return v;
        }
        if (auto* lit = std::get_if<ir::ArrayLit>(&rv)) {
            if (lit->elems.empty()) return llvm::Constant::getNullValue(arr_ty_);
            Type elem = tt_.elem(lit->type);
            llvm::Type* et = ty(elem);
            auto* at = llvm::ArrayType::get(et, lit->elems.size());
            llvm::Value* tmp = slot(at);
            for (size_t i = 0; i < lit->elems.size(); ++i) {
                b_.CreateStore(coerce(val(lit->elems[i]), et), b_.CreateConstGEP2_64(at, tmp, 0, i));
            }
            llvm::Value* out = slot(arr_ty_);
            b_.CreateCall(rt("qyl_arr_from", b_.getVoidTy(), {ptr_, i64_, i64_, ptr_}),
                          {out, llvm::ConstantInt::get(i64_, lit->elems.size()), size_of(elem), tmp});
            return b_.CreateLoad(arr_ty_, out);
        }
        if (auto* lit = std::get_if<ir::EnumLit>(&rv)) return enum_lit(*lit);
        if (auto* tag = std::get_if<ir::Tag>(&rv)) {
            auto [a, t] = place(tag->place);
            return b_.CreateSExt(b_.CreateLoad(i32_, b_.CreateStructGEP(ty(t), a, 0)), i64_);
        }
        const auto& fill = std::get<ir::ArrayFill>(rv);
        Type elem = tt_.elem(fill.type);
        llvm::Value* out = slot(arr_ty_);
        b_.CreateCall(rt("qyl_arr_fill", b_.getVoidTy(), {ptr_, i64_, i64_, ptr_, ptr_}),
                      {out, val(fill.count), size_of(elem), spill(coerce(val(fill.elem), ty(elem))), loc(fill.loc)});
        // [값; n]: 원소가 배열을 담고 있으면 원소마다 따로 복사해야 서로 공유하지 않는다
        if (tt_.contains_array(elem)) {
            for_each_elem(out, elem, [&](llvm::Value* e) {
                b_.CreateStore(copy(elem, b_.CreateLoad(ty(elem), e)), e);
            }, 1);
        }
        return b_.CreateLoad(arr_ty_, out);
    }

    llvm::Value* enum_lit(const ir::EnumLit& lit) {
        llvm::StructType* et = enum_ty(lit.type);
        llvm::Constant* tag = llvm::ConstantInt::get(i32_, lit.variant);
        llvm::StructType* pt = payload_ty(lit.type, lit.variant);
        auto store_payload = [&](llvm::Value* p) {
            for (size_t i = 0; i < lit.args.size(); ++i) {
                unsigned k = static_cast<unsigned>(i);
                b_.CreateStore(coerce(val(lit.args[i]), pt->getElementType(k)), b_.CreateStructGEP(pt, p, k));
            }
        };
        if (tt_.enum_boxed(lit.type)) {
            llvm::Value* v = b_.CreateInsertValue(llvm::Constant::getNullValue(et), tag, 0);
            if (!pt) return v;
            llvm::Value* p = b_.CreateCall(rt("qy_alloc", ptr_, {i64_}),
                                           {llvm::ConstantInt::get(i64_, dl_.getTypeAllocSize(pt).getFixedValue())});
            store_payload(p);
            return b_.CreateInsertValue(v, p, 1);
        }
        llvm::Value* a = slot(et);
        b_.CreateStore(llvm::Constant::getNullValue(et), a);
        b_.CreateStore(tag, b_.CreateStructGEP(et, a, 0));
        if (pt) store_payload(b_.CreateStructGEP(et, a, 1));
        return b_.CreateLoad(et, a);
    }

    llvm::Value* call(const ir::Call& c) {
        llvm::Function* f = fns_[c.fn];
        std::vector<llvm::Value*> args;
        for (const ir::Arg& arg : c.args) {
            if (auto* p = std::get_if<ir::Place>(&arg)) {
                args.push_back(place(*p).first);
            } else {
                llvm::Type* want = f->getFunctionType()->getParamType(static_cast<unsigned>(args.size()));
                args.push_back(coerce(val(std::get<ir::Value>(arg)), want));
            }
        }
        trace_call_site();
        llvm::CallInst* r = b_.CreateCall(f, args);
        return f->getReturnType()->isVoidTy() ? nullptr : r;
    }

    // 익명 함수 fn의 환경 구조체: 잡은 값을 env 순서대로 담는다
    llvm::StructType* env_ty(const std::vector<ir::LocalId>& env, const ir::Function& fn) {
        std::vector<llvm::Type*> fields;
        for (ir::LocalId id : env) fields.push_back(ty(fn.locals[id].type));
        return llvm::StructType::get(ctx_, fields);
    }

    // 함수 값 {함수 포인터, 환경 포인터}. 익명 함수는 잡은 값을 GC 힙의 환경에 담고 자신을 바로 가리킨다.
    // 잡은 값이 없으면 환경은 null이다. 최상위 함수는 환경을 받아 버리는 입구 함수(thunk)를 가리킨다
    llvm::Value* fn_value(const ir::FnValue& f) {
        auto index = static_cast<size_t>(f.fn);
        const ir::Function& target = prog_.fns[index];
        llvm::Value* v = llvm::Constant::getNullValue(fn_ty_);
        if (!target.takes_env) return b_.CreateInsertValue(v, thunk(index), 0);
        v = b_.CreateInsertValue(v, fns_[index], 0);
        if (f.env.empty()) return v;
        llvm::StructType* et = env_ty(target.env, target);
        llvm::Value* env = b_.CreateCall(rt("qy_alloc", ptr_, {i64_}),
                                         {llvm::ConstantInt::get(i64_, dl_.getTypeAllocSize(et).getFixedValue())});
        for (size_t k = 0; k < f.env.size(); ++k) {
            auto field = static_cast<unsigned>(k);
            b_.CreateStore(coerce(val(f.env[k]), et->getElementType(field)), b_.CreateStructGEP(et, env, field));
        }
        return b_.CreateInsertValue(v, env, 1);
    }

    // 함수 값은 {함수 포인터, 환경 포인터}다. 함수 포인터는 환경을 첫 인자로 더 받는다
    llvm::Value* call_value(const ir::CallValue& c) {
        const FnSig sig = tt_.fn_sig(c.type);
        std::vector<llvm::Type*> params{ptr_};
        for (size_t i = 0; i < sig.params.size(); ++i) params.push_back(sig.muts[i] ? ptr_ : ty(sig.params[i]));
        llvm::Type* ret = no_value(sig.ret) ? b_.getVoidTy() : ty(sig.ret);
        llvm::Value* fv = val(c.callee);
        std::vector<llvm::Value*> args{b_.CreateExtractValue(fv, 1)};
        for (const ir::Arg& arg : c.args) {
            if (auto* p = std::get_if<ir::Place>(&arg)) {
                args.push_back(place(*p).first);
            } else {
                args.push_back(coerce(val(std::get<ir::Value>(arg)), params[args.size()]));
            }
        }
        trace_call_site();
        llvm::CallInst* r = b_.CreateCall(llvm::FunctionType::get(ret, params, false), b_.CreateExtractValue(fv, 0), args);
        return ret->isVoidTy() ? nullptr : r;
    }

    // 함수 값으로 쓰는 함수의 입구. 환경 인자를 받아 버리고 원래 함수를 부른다. LLVM이 원래 함수를 안에
    // 펼치므로 호출이 한 번 더 생기지는 않는다
    llvm::Function* thunk(size_t index) {
        if (auto it = thunks_.find(index); it != thunks_.end()) return it->second;
        llvm::Function* f = fns_[index];
        llvm::FunctionType* ft = f->getFunctionType();
        std::vector<llvm::Type*> params{ptr_};
        for (llvm::Type* p : ft->params()) params.push_back(p);
        auto* t = llvm::Function::Create(llvm::FunctionType::get(ft->getReturnType(), params, false),
                                         llvm::GlobalValue::InternalLinkage, f->getName() + ".value", m_);
        thunks_[index] = t;
        llvm::IRBuilderBase::InsertPointGuard guard(b_);
        llvm::DebugLoc saved = b_.getCurrentDebugLocation();
        b_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "entry", t));
        no_loc();
        std::vector<llvm::Value*> args;
        for (unsigned i = 1; i < t->arg_size(); ++i) args.push_back(t->getArg(i));
        llvm::CallInst* r = b_.CreateCall(f, args);
        if (r->getType()->isVoidTy()) {
            b_.CreateRetVoid();
        } else {
            b_.CreateRet(r);
        }
        b_.SetCurrentDebugLocation(saved);
        return t;
    }

    llvm::Value* binary(const ir::Binary& bin) {
        llvm::Value* l = coerce(val(bin.lhs), ty(bin.operand_type));
        llvm::Value* r = coerce(val(bin.rhs), ty(bin.operand_type));
        if (bin.op == ir::BinOp::Eq) return eq(bin.operand_type, l, r);
        if (bin.op == ir::BinOp::Ne) return b_.CreateNot(eq(bin.operand_type, l, r));
        if (bin.operand_type == Type::Str) {  // 문자열은 ==, != 말고는 연결 +뿐이다 (sema가 막는다)
            llvm::Value* out = slot(str_ty_);
            b_.CreateCall(rt("qyl_str_concat", b_.getVoidTy(), {ptr_, ptr_, ptr_}), {out, spill(l), spill(r)});
            return b_.CreateLoad(str_ty_, out);
        }
        if (bin.operand_type.is_float()) {
            // 실수는 IEEE 754 그대로. 비교는 ordered라 NaN이 들어가면 거짓이다. %는 sema가 막는다
            switch (bin.op) {
                case ir::BinOp::Add: return b_.CreateFAdd(l, r);
                case ir::BinOp::Sub: return b_.CreateFSub(l, r);
                case ir::BinOp::Mul: return b_.CreateFMul(l, r);
                case ir::BinOp::Div: return b_.CreateFDiv(l, r);
                case ir::BinOp::Lt: return b_.CreateFCmpOLT(l, r);
                case ir::BinOp::Le: return b_.CreateFCmpOLE(l, r);
                case ir::BinOp::Gt: return b_.CreateFCmpOGT(l, r);
                case ir::BinOp::Ge: return b_.CreateFCmpOGE(l, r);
                default: return l;
            }
        }
        bool signed_ = bin.operand_type == Type::Str || bin.operand_type.is_signed();
        if (bin.checked) {
            namespace I = llvm::Intrinsic;
            Type t = bin.operand_type;
            switch (bin.op) {
                case ir::BinOp::Add:
                    return checked_op(signed_ ? I::sadd_with_overflow : I::uadd_with_overflow, l, r, bin.loc, "addition", t);
                case ir::BinOp::Sub:
                    return checked_op(signed_ ? I::ssub_with_overflow : I::usub_with_overflow, l, r, bin.loc, "subtraction", t);
                case ir::BinOp::Mul:
                    return checked_op(signed_ ? I::smul_with_overflow : I::umul_with_overflow, l, r, bin.loc, "multiplication", t);
                case ir::BinOp::Div: return div_mod(true, signed_, l, r, bin.loc, t);
                default: break;
            }
        }
        switch (bin.op) {
            // 정수 오버플로는 2의 보수로 감싼다. nsw를 붙이지 않으므로 LLVM에서도 정의된 동작이다
            case ir::BinOp::Add: return b_.CreateAdd(l, r);
            case ir::BinOp::Sub: return b_.CreateSub(l, r);
            case ir::BinOp::Mul: return b_.CreateMul(l, r);
            case ir::BinOp::Div: return div_mod(true, signed_, l, r, bin.loc);
            case ir::BinOp::Mod: return div_mod(false, signed_, l, r, bin.loc);
            case ir::BinOp::Lt: return signed_ ? b_.CreateICmpSLT(l, r) : b_.CreateICmpULT(l, r);
            case ir::BinOp::Le: return signed_ ? b_.CreateICmpSLE(l, r) : b_.CreateICmpULE(l, r);
            case ir::BinOp::Gt: return signed_ ? b_.CreateICmpSGT(l, r) : b_.CreateICmpUGT(l, r);
            case ir::BinOp::Ge: return signed_ ? b_.CreateICmpSGE(l, r) : b_.CreateICmpUGE(l, r);
            default: return l;
        }
    }

    // 오버플로 검사가 붙은 연산 (-g 빌드). 결과가 범위를 넘으면 "<what> overflowed <타입>"으로 패닉한다
    llvm::Value* checked_op(llvm::Intrinsic::ID id, llvm::Value* l, llvm::Value* r, ir::SrcLoc at, const std::string& what,
                            Type t) {
        llvm::Value* pair = b_.CreateBinaryIntrinsic(id, l, r);
        panic_if(b_.CreateExtractValue(pair, 1), at, overflow_message(what, t));
        return b_.CreateExtractValue(pair, 0);
    }

    static std::string overflow_message(const std::string& what, Type t) {
        return what + " overflowed " + type_name(t);
    }

    // cond가 참이면 패닉한다
    void panic_if(llvm::Value* cond, ir::SrcLoc at, const std::string& msg) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        auto* bad = llvm::BasicBlock::Create(ctx_, "overflow", f);
        auto* ok = llvm::BasicBlock::Create(ctx_, "overflow.ok", f);
        b_.CreateCondBr(cond, bad, ok);
        b_.SetInsertPoint(bad);
        b_.CreateCall(rt("qyl_panic", b_.getVoidTy(), {ptr_, ptr_}, true), {loc(at), cstr(msg)});
        b_.CreateUnreachable();
        b_.SetInsertPoint(ok);
    }

    // 0으로 나누면 패닉한다. 최솟값 / -1은 오버플로이므로 -1로 나눌 때는 sdiv 대신 부호만 바꾼다.
    // checked_type이 있으면(-g 빌드) 최솟값 / -1은 패닉한다
    llvm::Value* div_mod(bool is_div, bool is_signed, llvm::Value* l, llvm::Value* r, ir::SrcLoc at,
                         std::optional<Type> checked_type = std::nullopt) {
        llvm::Type* t = l->getType();
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        auto* zero = llvm::BasicBlock::Create(ctx_, "div.zero", f);
        auto* ok = llvm::BasicBlock::Create(ctx_, "div.ok", f);
        b_.CreateCondBr(b_.CreateICmpEQ(r, llvm::ConstantInt::get(t, 0)), zero, ok);
        b_.SetInsertPoint(zero);
        b_.CreateCall(rt("qyl_panic", b_.getVoidTy(), {ptr_, ptr_}, true),
                      {loc(at), cstr(is_div ? "division by zero" : "remainder by zero")});
        b_.CreateUnreachable();
        b_.SetInsertPoint(ok);
        if (!is_signed) return is_div ? b_.CreateUDiv(l, r) : b_.CreateURem(l, r);
        llvm::Value* minus_one = b_.CreateICmpEQ(r, llvm::Constant::getAllOnesValue(t));
        if (checked_type) {
            auto* it = llvm::cast<llvm::IntegerType>(t);
            llvm::Value* is_min = b_.CreateICmpEQ(l, llvm::ConstantInt::get(it, llvm::APInt::getSignedMinValue(it->getBitWidth())));
            panic_if(b_.CreateAnd(minus_one, is_min), at, overflow_message("division", *checked_type));
        }
        llvm::Value* safe = b_.CreateSelect(minus_one, llvm::ConstantInt::get(t, 1), r);
        if (is_div) return b_.CreateSelect(minus_one, b_.CreateSub(llvm::ConstantInt::get(t, 0), l), b_.CreateSDiv(l, safe));
        return b_.CreateSelect(minus_one, llvm::ConstantInt::get(t, 0), b_.CreateSRem(l, safe));
    }

    // 숫자 타입 바꾸기 (to_u8, to_f64 등). 실수 → 정수는 fptosi.sat: 0 쪽으로 버리고 범위를 넘으면 끝값, NaN은 0
    llvm::Value* num_conv(llvm::Value* x, Type from, Type to) {
        llvm::Type* t = ty(to);
        if (from.is_integer() && to.is_integer()) return b_.CreateIntCast(x, t, from.is_signed());
        if (from.is_integer()) return from.is_signed() ? b_.CreateSIToFP(x, t) : b_.CreateUIToFP(x, t);
        if (to.is_float()) return b_.CreateFPCast(x, t);
        auto id = to.is_signed() ? llvm::Intrinsic::fptosi_sat : llvm::Intrinsic::fptoui_sat;
        return b_.CreateIntrinsic(id, {t, x->getType()}, {x});
    }

    llvm::Value* intrinsic(const ir::Intrinsic& in) {
        auto arg = [&](size_t i) { return val(in.args[i]); };
        auto sarg = [&](size_t i) { return spill(coerce(arg(i), str_ty_)); };
        llvm::Type* void_ = b_.getVoidTy();
        // 결과를 out 자리로 받는 런타임 함수를 부르고 결과를 읽는다
        auto out_call = [&](const char* name, llvm::Type* out_ty, std::vector<llvm::Type*> params,
                            std::vector<llvm::Value*> args) {
            llvm::Value* out = slot(out_ty);
            params.insert(params.begin(), ptr_);
            args.insert(args.begin(), out);
            b_.CreateCall(rt(name, void_, params), args);
            return b_.CreateLoad(out_ty, out);
        };
        switch (in.op) {
            case Builtin::ArrLen: return b_.CreateExtractValue(arg(0), 1);
            case Builtin::StrLen: return b_.CreateExtractValue(arg(0), 1);
            case Builtin::ArrPush: {
                llvm::Value* target = place(*in.target).first;
                llvm::Value* p = b_.CreateCall(rt("qy_arr_push", ptr_, {ptr_, i64_}), {target, size_of(in.elem)});
                b_.CreateStore(coerce(arg(0), ty(in.elem)), p);
                return nullptr;
            }
            case Builtin::ArrPop: {
                llvm::Value* target = place(*in.target).first;
                llvm::Value* p = b_.CreateCall(rt("qyl_arr_pop", ptr_, {ptr_, i64_, ptr_}),
                                               {target, size_of(in.elem), loc(in.loc)});
                return b_.CreateLoad(ty(in.elem), p);
            }
            case Builtin::StrByteAt: return str_byte_at(coerce(arg(0), str_ty_), arg(1), in.loc);
            case Builtin::StrSlice: return str_slice(coerce(arg(0), str_ty_), arg(1), arg(2), in.loc);
            case Builtin::StrSplit:
                return out_call("qyl_str_split", arr_ty_, {ptr_, ptr_, ptr_}, {sarg(0), sarg(1), loc(in.loc)});
            case Builtin::StrSplitWs: return out_call("qyl_str_split_ws", arr_ty_, {ptr_}, {sarg(0)});
            case Builtin::StrLines: return out_call("qyl_str_lines", arr_ty_, {ptr_}, {sarg(0)});
            case Builtin::StrTrim: return out_call("qyl_str_trim", str_ty_, {ptr_}, {sarg(0)});
            case Builtin::StrJoin:
                return out_call("qyl_str_join", str_ty_, {ptr_, ptr_}, {spill(coerce(arg(0), arr_ty_)), sarg(1)});
            case Builtin::StrContains:
                return truthy(b_.CreateCall(rt("qyl_str_contains", i64_, {ptr_, ptr_}), {sarg(0), sarg(1)}));
            case Builtin::StrStartsWith:
                return truthy(b_.CreateCall(rt("qyl_str_starts_with", i64_, {ptr_, ptr_}), {sarg(0), sarg(1)}));
            case Builtin::StrParseOk:
                if (in.ret.is_float()) return truthy(b_.CreateCall(rt("qyl_str_parse_float_ok", i64_, {ptr_}), {sarg(0)}));
                return truthy(b_.CreateCall(rt("qyl_str_parse_ok", i64_, {ptr_, i64_, i64_}),
                                            {sarg(0), llvm::ConstantInt::get(i64_, static_cast<uint64_t>(in.ret.bits())),
                                             llvm::ConstantInt::get(i64_, in.ret.is_signed() ? 1 : 0)}));
            case Builtin::StrParseValue:
                if (in.ret.is_float()) {
                    llvm::Value* d = b_.CreateCall(rt("qyl_str_parse_float", b_.getDoubleTy(), {ptr_, i64_}),
                                                   {sarg(0), llvm::ConstantInt::get(i64_, in.ret == Type::F32 ? 1 : 0)});
                    return in.ret == Type::F32 ? b_.CreateFPTrunc(d, ty(in.ret)) : d;
                }
                return b_.CreateTrunc(b_.CreateCall(rt("qyl_str_parse_value", i64_, {ptr_}), {sarg(0)}), ty(in.ret));
            case Builtin::IntConv: return num_conv(arg(0), in.elem, in.ret);
            case Builtin::FloatToStr:
                return out_call("qyl_float_to_str", str_ty_, {b_.getDoubleTy(), i64_},
                                {b_.CreateFPExt(arg(0), b_.getDoubleTy()),
                                 llvm::ConstantInt::get(i64_, in.elem == Type::F32 ? 1 : 0)});
            case Builtin::IntToStr: return out_call("qyl_int_to_str", str_ty_, {i64_}, {coerce(arg(0), i64_)});
            case Builtin::U64ToStr: return out_call("qyl_u64_to_str", str_ty_, {i64_}, {arg(0)});
            case Builtin::BoolToStr: return out_call("qyl_bool_to_str", str_ty_, {i64_}, {coerce(arg(0), i64_)});
            case Builtin::HashInt:
                return b_.CreateCall(rt("qy_hash_int", i64_, {i64_}), {b_.CreateIntCast(arg(0), i64_, in.elem.is_signed())});
            case Builtin::HashBool: return b_.CreateCall(rt("qy_hash_int", i64_, {i64_}), {coerce(arg(0), i64_)});
            case Builtin::HashStr: return b_.CreateCall(rt("qyl_hash_str", i64_, {ptr_}), {sarg(0)});
            case Builtin::Args: return out_call("qyl_args", arr_ty_, {}, {});
            case Builtin::ReadFile: return out_call("qyl_read_file", str_ty_, {ptr_}, {sarg(0)});
            case Builtin::WriteFile:
                b_.CreateCall(rt("qyl_write_file", void_, {ptr_, ptr_}), {sarg(0), sarg(1)});
                return nullptr;
            case Builtin::ReadStdin: return out_call("qyl_read_stdin", str_ty_, {}, {});
            case Builtin::ReadLine: return out_call("qyl_read_line", str_ty_, {}, {});
            case Builtin::StdinEof: return truthy(b_.CreateCall(rt("qyl_stdin_eof", i64_, {}), {}));
            case Builtin::IoError: return out_call("qyl_io_error", str_ty_, {}, {});
            case Builtin::Eprint:
                b_.CreateCall(rt("qyl_eprint_str", void_, {ptr_}), {sarg(0)});
                return nullptr;
            case Builtin::Exit:
                b_.CreateCall(rt("qyl_exit", void_, {i64_}, true), {arg(0)});
                return nullptr;  // lowering이 뒤에 unreachable을 둔다
            case Builtin::None:
            case Builtin::Print:
            case Builtin::Panic:
            case Builtin::StrToInt:
            case Builtin::StrIterChars:
            case Builtin::WrapAdd:
            case Builtin::WrapSub:
            case Builtin::WrapMul:
                break;  // lowering이 따로 처리한다
        }
        return nullptr;
    }

    // ---- 문장 ----

    void emit_block(const ir::Block& block) {
        for (const ir::Stmt& s : block) emit_stmt(s);
    }

    void emit_stmt(const ir::Stmt& stmt) {
        set_loc(stmt.loc);
        stmt_loc_ = stmt.loc;
        const auto& k = stmt.kind;
        if (auto* s = std::get_if<ir::Assign>(&k)) {
            llvm::Value* v = rvalue(s->rvalue);
            auto [a, t] = place(s->dst);
            b_.CreateStore(coerce(v, ty(t)), a);
        } else if (auto* s = std::get_if<ir::Eval>(&k)) {
            rvalue(s->rvalue);
        } else if (auto* s = std::get_if<ir::Print>(&k)) {
            b_.CreateCall(rt("qyl_print_str", b_.getVoidTy(), {ptr_}), {spill(coerce(val(s->value), str_ty_))});
        } else if (auto* s = std::get_if<ir::If>(&k)) {
            emit_if(*s);
        } else if (auto* s = std::get_if<ir::Loop>(&k)) {
            llvm::Function* f = b_.GetInsertBlock()->getParent();
            auto* head = llvm::BasicBlock::Create(ctx_, "loop", f);
            auto* exit = llvm::BasicBlock::Create(ctx_, "loop.exit", f);
            b_.CreateBr(head);
            b_.SetInsertPoint(head);
            loops_.push_back({head, exit});
            emit_block(s->body);
            loops_.pop_back();
            if (!terminated(b_.GetInsertBlock())) b_.CreateBr(head);
            b_.SetInsertPoint(exit);
        } else if (std::holds_alternative<ir::Break>(k)) {
            b_.CreateBr(loops_.back().second);
            start_dead_block();
        } else if (std::holds_alternative<ir::Continue>(k)) {
            b_.CreateBr(loops_.back().first);
            start_dead_block();
        } else if (auto* s = std::get_if<ir::Return>(&k)) {
            if (fn_->ret == Type::Unit || !s->value) {
                trace_pop();
                b_.CreateRetVoid();
            } else {
                llvm::Value* v = coerce(val(*s->value), ty(fn_->ret));
                trace_pop();
                b_.CreateRet(v);
            }
            start_dead_block();
        } else if (auto* s = std::get_if<ir::Panic>(&k)) {
            llvm::Value* at = s->at_caller ? static_cast<llvm::Value*>(caller_) : loc(s->loc);
            b_.CreateCall(rt("qyl_panic_str", b_.getVoidTy(), {ptr_, ptr_}, true),
                          {at, spill(coerce(val(s->message), str_ty_))});
            b_.CreateUnreachable();
            start_dead_block();
        } else if (auto* s = std::get_if<ir::SetCaller>(&k)) {
            b_.CreateStore(b_.CreateLoad(loc_ty_, loc(s->loc)), caller_);
        } else {
            b_.CreateUnreachable();
            start_dead_block();
        }
    }

    void emit_if(const ir::If& s) {
        llvm::Function* f = b_.GetInsertBlock()->getParent();
        auto* then_bb = llvm::BasicBlock::Create(ctx_, "then", f);
        auto* else_bb = llvm::BasicBlock::Create(ctx_, "else", f);
        auto* merge = llvm::BasicBlock::Create(ctx_, "endif", f);
        b_.CreateCondBr(coerce(val(s.cond), i1_), then_bb, else_bb);
        b_.SetInsertPoint(then_bb);
        emit_block(s.then_block);
        if (!terminated(b_.GetInsertBlock())) b_.CreateBr(merge);
        b_.SetInsertPoint(else_bb);
        emit_block(s.else_block);
        if (!terminated(b_.GetInsertBlock())) b_.CreateBr(merge);
        b_.SetInsertPoint(merge);
    }

    const ir::Program& prog_;
    llvm::Module& m_;
    llvm::LLVMContext& ctx_;
    llvm::IRBuilder<> b_;
    TypeTable& tt_;
    const llvm::DataLayout& dl_;

    llvm::Type *ptr_, *i64_, *i32_, *i8_, *i1_;
    llvm::StructType *str_ty_, *arr_ty_, *fn_ty_, *loc_ty_;
    llvm::GlobalVariable* caller_;
    // -g 빌드의 호출 경로. 런타임의 qy_trace, qy_trace_depth (QY_TRACE_CAP과 칸 수가 같아야 한다)
    static constexpr uint64_t kTraceCap = 65536;
    llvm::StructType* frame_ty_ = nullptr;
    llvm::GlobalVariable* trace_ = nullptr;
    llvm::GlobalVariable* trace_depth_ = nullptr;
    ir::SrcLoc stmt_loc_{};  // 지금 내보내는 IR 문장의 위치. 호출 위치로 쓴다

    std::vector<llvm::Function*> fns_;
    std::map<size_t, llvm::Function*> thunks_;  // 함수 값으로 쓴 함수의 입구 (thunk)
    std::map<Type, llvm::StructType*> adts_;
    std::map<Type, llvm::Function*> copy_fns_, eq_fns_;
    std::map<std::string, llvm::Constant*> cstrs_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, llvm::Constant*> locs_;

    const ir::Function* fn_ = nullptr;
    std::vector<llvm::Value*> locals_;                                  // 지역 변수의 주소
    std::vector<std::pair<llvm::BasicBlock*, llvm::BasicBlock*>> loops_;  // continue, break 대상

    std::unique_ptr<llvm::DIBuilder> di_;  // -g일 때만 있다
    llvm::DICompileUnit* cu_ = nullptr;
    llvm::DISubprogram* sp_ = nullptr;      // 지금 만드는 함수
    std::string cwd_;
    std::vector<llvm::DIFile*> di_files_;
    std::map<Type, llvm::DIType*> di_types_;
    std::map<std::string, llvm::DIType*> di_basics_;
};

void optimize(llvm::Module& m, llvm::TargetMachine* tm) {
    llvm::LoopAnalysisManager lam;
    llvm::FunctionAnalysisManager fam;
    llvm::CGSCCAnalysisManager cgam;
    llvm::ModuleAnalysisManager mam;
    llvm::PassBuilder pb(tm);
    pb.registerModuleAnalyses(mam);
    pb.registerCGSCCAnalyses(cgam);
    pb.registerFunctionAnalyses(fam);
    pb.registerLoopAnalyses(lam);
    pb.crossRegisterProxies(lam, fam, cgam, mam);
    llvm::ModulePassManager mpm = pb.buildPerModuleDefaultPipeline(llvm::OptimizationLevel::O2);
    mpm.run(m, mam);
}

}  // namespace

std::string generate_llvm(const ir::Program& program, const LlvmOptions& opts) {
    static const bool initialized = [] {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        return true;
    }();
    (void)initialized;

    llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
    std::string error;
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, error);
    if (!target) return "could not find LLVM target: " + error;
    std::unique_ptr<llvm::TargetMachine> tm(
        target->createTargetMachine(triple, "generic", "", llvm::TargetOptions(), llvm::Reloc::PIC_, std::nullopt,
                                    opts.debug ? llvm::CodeGenOptLevel::None : llvm::CodeGenOptLevel::Default));

    llvm::LLVMContext ctx;
    llvm::Module m("qylang", ctx);
    m.setTargetTriple(triple);
    m.setDataLayout(tm->createDataLayout());
    LGen(program, m, opts.debug).run();

    std::string verify;
    llvm::raw_string_ostream vs(verify);
    if (llvm::verifyModule(m, &vs)) return "generated LLVM IR is invalid (compiler bug):\n" + verify;
    if (opts.optimize) optimize(m, tm.get());

    std::error_code ec;
    llvm::raw_fd_ostream out(opts.output, ec, llvm::sys::fs::OF_None);
    if (ec) return "cannot write file: " + opts.output + ": " + ec.message();
    if (opts.emit_ir) {
        m.print(out, nullptr);
        return "";
    }
    llvm::legacy::PassManager pm;
    if (tm->addPassesToEmitFile(pm, out, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        return "cannot emit object files for this target";
    }
    pm.run(m);
    return "";
}

}  // namespace qy
