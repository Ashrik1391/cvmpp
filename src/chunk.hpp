#pragma once

#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <utility>

namespace cvm {

struct Value {
    enum class Kind : uint8_t { Nil, Int, Bool };

    Kind kind = Kind::Nil;
    int64_t payload = 0;

    static constexpr Value nil() { return Value{Kind::Nil, 0}; }
    static constexpr Value from_int(int64_t v) { return Value{Kind::Int, v}; }
    static constexpr Value from_bool(bool b) { return Value{Kind::Bool, b ? 1 : 0}; }

    constexpr bool is_nil() const { return kind == Kind::Nil; }
    constexpr bool is_int() const { return kind == Kind::Int; }
    constexpr bool is_bool() const { return kind == Kind::Bool; }

    constexpr int64_t as_int() const { return payload; }
    constexpr bool as_bool() const { return payload != 0; }

    constexpr bool operator==(const Value& o) const {
        return kind == o.kind && payload == o.payload;
    }
    constexpr bool operator!=(const Value& o) const { return !(*this == o); }
};

struct ValueHash {
    size_t operator()(const Value& v) const noexcept {
        size_t h1 = std::hash<uint8_t>{}(static_cast<uint8_t>(v.kind));
        size_t h2 = std::hash<int64_t>{}(v.payload);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

inline std::ostream& operator<<(std::ostream& os, const Value& v) {
    if (v.is_int())       os << v.as_int();
    else if (v.is_bool()) os << (v.as_bool() ? "true" : "false");
    else                  os << "nil";
    return os;
}

enum class OpCode : uint8_t {
    CONST = 0,
    TRUE,
    FALSE,
    NIL,
    POP,
    GET_LOCAL,
    SET_LOCAL,
    GET_GLOBAL,
    SET_GLOBAL,
    ADD,
    SUB,
    MUL,
    DIV,
    MOD,
    NEG,
    NOT,
    EQ,
    NEQ,
    LT,
    LE,
    GT,
    GE,
    JMP,
    JMP_IF_FALSE,
    LOOP,
    CALL,
    RET,
    INPUT,
    PRINT,
    HALT
};

inline constexpr size_t opcode_size(OpCode op) {
    switch (op) {
        case OpCode::CONST:
        case OpCode::GET_LOCAL:
        case OpCode::SET_LOCAL:
        case OpCode::GET_GLOBAL:
        case OpCode::SET_GLOBAL:
        case OpCode::JMP:
        case OpCode::JMP_IF_FALSE:
        case OpCode::LOOP:
            return 3;
        case OpCode::CALL:
            return 4;
        default:
            return 1;
    }
}

struct Chunk {
    std::vector<uint8_t> code;
    std::vector<int> lines;
private:
    std::vector<Value> constants_;
    std::vector<std::string> global_names_;
    std::unordered_map<Value, uint16_t, ValueHash> const_cache_;
    size_t indexed_consts_ = 0;
    std::unordered_map<std::string, uint16_t> global_cache_;
    size_t indexed_globals_ = 0;

public:
    const std::vector<Value>& constants() const noexcept { return constants_; }
    const std::vector<std::string>& global_names() const noexcept { return global_names_; }

    void replace_constants(std::vector<Value> values) {
        if (values.size() > size_t{UINT16_MAX} + 1) throw std::runtime_error("Constant pool overflow");
        constants_ = std::move(values);
        const_cache_.clear();
        indexed_consts_ = 0;
    }

    void replace_global_names(std::vector<std::string> names) {
        if (names.size() > size_t{UINT16_MAX} + 1) throw std::runtime_error("Global variable limit overflow");
        global_names_ = std::move(names);
        global_cache_.clear();
        indexed_globals_ = 0;
    }

    void emit_u8(uint8_t byte, int line) {
        code.push_back(byte);
        lines.push_back(line);
    }

    void emit_op(OpCode op, int line) {
        emit_u8(static_cast<uint8_t>(op), line);
    }

    void emit_u16(uint16_t val, int line) {
        emit_u8(static_cast<uint8_t>((val >> 8) & 0xFF), line);
        emit_u8(static_cast<uint8_t>(val & 0xFF), line);
    }

    void sync_const_cache() {
        if (constants_.size() < indexed_consts_) {
            const_cache_.clear();
            indexed_consts_ = 0;
        }
        for (; indexed_consts_ < constants_.size(); ++indexed_consts_) {
            const_cache_.emplace(constants_[indexed_consts_], static_cast<uint16_t>(indexed_consts_));
        }
    }

    void sync_global_cache() {
        if (global_names_.size() < indexed_globals_) {
            global_cache_.clear();
            indexed_globals_ = 0;
        }
        for (; indexed_globals_ < global_names_.size(); ++indexed_globals_) {
            global_cache_.emplace(global_names_[indexed_globals_], static_cast<uint16_t>(indexed_globals_));
        }
    }

    uint16_t add_constant(Value v, bool dedup = true) {
        if (dedup) {
            sync_const_cache();
            auto it = const_cache_.find(v);
            if (it != const_cache_.end()) return it->second;
        }
        if (constants_.size() > UINT16_MAX) {
            throw std::runtime_error("Constant pool overflow");
        }
        uint16_t idx = static_cast<uint16_t>(constants_.size());
        constants_.push_back(v);
        if (dedup) {
            const_cache_.emplace(v, idx);
            indexed_consts_ = constants_.size();
        }
        return idx;
    }

    uint16_t add_global(const std::string& name) {
        sync_global_cache();
        auto it = global_cache_.find(name);
        if (it != global_cache_.end()) return it->second;
        if (global_names_.size() > UINT16_MAX) {
            throw std::runtime_error("Global variable limit overflow");
        }
        uint16_t slot = static_cast<uint16_t>(global_names_.size());
        global_names_.push_back(name);
        global_cache_.emplace(global_names_.back(), slot);
        indexed_globals_ = global_names_.size();
        return slot;
    }

    size_t emit_jump(OpCode op, int line) {
        emit_op(op, line);
        size_t operand_offset = code.size();
        emit_u16(0xFFFF, line);
        return operand_offset;
    }

    void patch_jump(size_t operand_offset) {
        if (operand_offset > code.size() || code.size() - operand_offset < 2) {
            throw std::runtime_error("Invalid jump operand offset");
        }
        size_t jump = code.size() - (operand_offset + 2);
        if (jump > UINT16_MAX) {
            throw std::runtime_error("Jump distance exceeds 16-bit offset");
        }
        code[operand_offset]     = static_cast<uint8_t>((jump >> 8) & 0xFF);
        code[operand_offset + 1] = static_cast<uint8_t>(jump & 0xFF);
    }

    void emit_loop(size_t loop_start, int line) {
        if (loop_start > code.size()) throw std::runtime_error("Invalid loop offset");
        emit_op(OpCode::LOOP, line);
        size_t jump = (code.size() + 2) - loop_start;
        if (jump > UINT16_MAX) {
            throw std::runtime_error("Loop body exceeds 16-bit backward jump");
        }
        emit_u16(static_cast<uint16_t>(jump), line);
    }

    uint16_t read_u16(size_t offset) const {
        if (offset > code.size() || code.size() - offset < 2) {
            throw std::runtime_error("Truncated u16 operand");
        }
        return static_cast<uint16_t>((static_cast<uint16_t>(code[offset]) << 8) |
                                     static_cast<uint16_t>(code[offset + 1]));
    }

    // Structural validation is shared by the VM, optimizer and disassembler.
    // Falling off the end of a top-level chunk is permitted; function frames
    // must still terminate with RET (enforced by the VM).
    OpCode validate_instruction(size_t offset) const {
        if (offset >= code.size()) throw std::runtime_error("Instruction offset out of bounds");
        if (lines.size() != code.size()) throw std::runtime_error("Invalid bytecode line table");
        auto byte = code[offset];
        if (byte > static_cast<uint8_t>(OpCode::HALT)) throw std::runtime_error("Unknown opcode");
        auto op = static_cast<OpCode>(byte);
        if (opcode_size(op) > code.size() - offset) {
            if (op == OpCode::CALL && code.size() - offset == 3)
                throw std::runtime_error("Truncated u8 operand");
            throw std::runtime_error("Truncated u16 operand");
        }
        if (op == OpCode::CONST && read_u16(offset + 1) >= constants_.size())
            throw std::runtime_error("Constant index out of bounds");
        return op;
    }

    void validate_structure() const {
        if (lines.size() != code.size()) throw std::runtime_error("Invalid bytecode line table");
        std::vector<bool> boundary(code.size() + 1, false);
        for (size_t off = 0; off < code.size();) {
            boundary[off] = true;
            off += opcode_size(validate_instruction(off));
        }
        boundary[code.size()] = true;
        for (size_t off = 0; off < code.size();) {
            auto op = static_cast<OpCode>(code[off]);
            if (op == OpCode::JMP || op == OpCode::JMP_IF_FALSE || op == OpCode::LOOP) {
                size_t next = off + 3;
                size_t dist = read_u16(off + 1);
                size_t target;
                if (op == OpCode::LOOP) {
                    if (dist > next) throw std::runtime_error("Invalid loop offset");
                    target = next - dist;
                } else {
                    if (dist > code.size() - next) throw std::runtime_error("Jump target out of bounds");
                    target = next + dist;
                }
                if (!boundary[target]) throw std::runtime_error("Jump target is not an instruction boundary");
            }
            off += opcode_size(op);
        }
    }

    size_t disassemble_instruction(size_t offset, std::ostream& os,
                                   const std::vector<std::string>* fn_names = nullptr) const {
        auto op = validate_instruction(offset);
        os << std::setw(4) << std::setfill('0') << offset << std::setfill(' ') << "  ";
        if (offset > 0 && lines[offset] == lines[offset - 1]) {
            os << "   | ";
        } else {
            os << std::setw(4) << lines[offset] << " ";
        }

        auto simple = [&](const char* name) {
            os << name << "\n";
            return offset + 1;
        };
        auto with_u16 = [&](const char* name) {
            uint16_t slot = read_u16(offset + 1);
            os << std::left << std::setw(14) << name << std::right << std::setw(4) << slot << "\n";
            return offset + 3;
        };
        auto with_const = [&](const char* name) {
            uint16_t idx = read_u16(offset + 1);
            os << std::left << std::setw(14) << name << std::right
               << std::setw(4) << idx << " (" << constants_[idx] << ")\n";
            return offset + 3;
        };
        auto with_global = [&](const char* name) {
            uint16_t slot = read_u16(offset + 1);
            os << std::left << std::setw(14) << name << std::right << std::setw(4) << slot;
            if (slot < global_names_.size()) os << " (" << global_names_[slot] << ")";
            os << "\n";
            return offset + 3;
        };
        auto with_call = [&](const char* name) {
            uint16_t id = read_u16(offset + 1);
            uint8_t argc = (offset + 3 < code.size()) ? code[offset + 3] : 0;
            os << std::left << std::setw(14) << name << std::right << std::setw(4) << id;
            if (fn_names && id < fn_names->size()) os << " (" << (*fn_names)[id] << ")";
            os << " argc=" << static_cast<unsigned>(argc) << "\n";
            return offset + 4;
        };
        auto with_jump = [&](const char* name, int sign) {
            uint16_t jump = read_u16(offset + 1);
            size_t target = static_cast<size_t>(
                static_cast<int64_t>(offset + 3) + sign * static_cast<int64_t>(jump));
            os << std::left << std::setw(14) << name << std::right
               << std::setw(4) << offset << " -> " << target << "\n";
            return offset + 3;
        };

        switch (op) {
            case OpCode::CONST:        return with_const("OP_CONST");
            case OpCode::TRUE:         return simple("OP_TRUE");
            case OpCode::FALSE:        return simple("OP_FALSE");
            case OpCode::NIL:          return simple("OP_NIL");
            case OpCode::POP:          return simple("OP_POP");
            case OpCode::GET_LOCAL:    return with_u16("OP_GET_LOCAL");
            case OpCode::SET_LOCAL:    return with_u16("OP_SET_LOCAL");
            case OpCode::GET_GLOBAL:   return with_global("OP_GET_GLOBAL");
            case OpCode::SET_GLOBAL:   return with_global("OP_SET_GLOBAL");
            case OpCode::ADD:          return simple("OP_ADD");
            case OpCode::SUB:          return simple("OP_SUB");
            case OpCode::MUL:          return simple("OP_MUL");
            case OpCode::DIV:          return simple("OP_DIV");
            case OpCode::MOD:          return simple("OP_MOD");
            case OpCode::NEG:          return simple("OP_NEG");
            case OpCode::NOT:          return simple("OP_NOT");
            case OpCode::EQ:           return simple("OP_EQ");
            case OpCode::NEQ:          return simple("OP_NEQ");
            case OpCode::LT:           return simple("OP_LT");
            case OpCode::LE:           return simple("OP_LE");
            case OpCode::GT:           return simple("OP_GT");
            case OpCode::GE:           return simple("OP_GE");
            case OpCode::JMP:          return with_jump("OP_JMP", +1);
            case OpCode::JMP_IF_FALSE: return with_jump("OP_JMP_IF_FALSE", +1);
            case OpCode::LOOP:         return with_jump("OP_LOOP", -1);
            case OpCode::CALL:         return with_call("OP_CALL");
            case OpCode::RET:          return simple("OP_RET");
            case OpCode::INPUT:        return simple("OP_INPUT");
            case OpCode::PRINT:        return simple("OP_PRINT");
            case OpCode::HALT:         return simple("OP_HALT");
        }
        os << "UNKNOWN(" << static_cast<int>(code[offset]) << ")\n";
        return offset + 1;
    }

    void disassemble(std::string_view title, std::ostream& os = std::cout,
                     const std::vector<std::string>* fn_names = nullptr) const {
        validate_structure();
        os << "== " << title << " (" << code.size() << " bytes) ==\n";
        for (size_t offset = 0; offset < code.size();) {
            offset = disassemble_instruction(offset, os, fn_names);
        }
    }
};

struct Function {
    std::string name;
    uint8_t arity = 0;
    Chunk chunk;
};

} // namespace cvm
