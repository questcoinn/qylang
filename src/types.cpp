#include "types.hpp"

namespace qy {

TypeTable& type_table() {
    static TypeTable table;
    return table;
}

Type TypeTable::array_of(Type elem) {
    for (size_t i = 0; i < array_elems_.size(); ++i) {
        if (array_elems_[i] == elem) return array_at(i);
    }
    array_elems_.push_back(elem);
    return array_at(array_elems_.size() - 1);
}

bool TypeTable::contains_array(Type t) const {
    if (t.is_array()) return true;
    if (!t.is_struct()) return false;
    // 구조체가 자기 자신을 값으로 담는 경우는 sema가 에러로 막으므로 무한히 돌지 않는다
    for (const FieldDef& f : structs[t.id].fields) {
        if (contains_array(f.type)) return true;
    }
    return false;
}

std::string type_name(Type t) {
    switch (t.kind) {
        case Type::Kind::Int: return "int";
        case Type::Kind::Bool: return "bool";
        case Type::Kind::Str: return "str";
        case Type::Kind::Unit: return "()";
        case Type::Kind::Never: return "!";
        case Type::Kind::Error: return "<에러>";
        case Type::Kind::Struct: return type_table().structs[t.id].name;
        case Type::Kind::Array: return "[" + type_name(type_table().elem(t)) + "]";
    }
    return "?";
}

}  // namespace qy
