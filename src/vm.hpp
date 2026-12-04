#pragma once

#include "chunk.hpp"

#include <iostream>
#include <charconv>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cvm {

enum class DispatchMode : uint8_t { Switch, Threaded };

class VM {
public:
    static constexpr size_t MAX_CALL_DEPTH = 1024;

    explicit VM(bool trace = false, DispatchMode mode = DispatchMode::Threaded)
        : trace_(trace), mode_(mode) {
        stack_.reserve(4096);
        frames_.reserve(MAX_CALL_DEPTH);
    }

    void set_trace(bool trace) { trace_ = trace; }
    void set_dispatch(DispatchMode mode) { mode_ = mode; }
    void reset() { stack_.clear(); globals_.clear(); initialized_.clear(); frames_.clear(); }
    DispatchMode effective_dispatch() const noexcept {
#if defined(__GNUC__) || defined(__clang__)
        if (!trace_ && mode_ == DispatchMode::Threaded) return DispatchMode::Threaded;
#endif
        return DispatchMode::Switch;
    }

    void run(const Chunk& entry, const std::vector<Function>& functions = {},
             std::istream& in = std::cin, std::ostream& out = std::cout,
             bool reset_globals = true) {
        stack_.clear();
        frames_.clear();

        entry.validate_structure();
        for (const auto& fn : functions) fn.chunk.validate_structure();

        if (reset_globals) {
            globals_.assign(entry.global_names().size(), Value::nil());
            initialized_.assign(globals_.size(), false);
        } else if (globals_.size() < entry.global_names().size()) {
            globals_.resize(entry.global_names().size(), Value::nil());
            initialized_.resize(globals_.size(), false);
        }

        frames_.push_back(CallFrame{&entry, 0, 0, "<script>"});

#if defined(__GNUC__) || defined(__clang__)
        if (effective_dispatch() == DispatchMode::Threaded) {
            run_threaded(functions, in, out);
            return;
        }
#endif
        run_switch(functions, in, out);
    }

private:
    struct CallFrame {
        const Chunk* chunk;
        size_t ip;
        size_t base;
        std::string_view name;
    };

    bool trace_;
    DispatchMode mode_;
    std::vector<Value> stack_;
    std::vector<Value> globals_;
    std::vector<bool> initialized_;
    std::vector<CallFrame> frames_;

    static bool read_integer(std::istream& in, int64_t& value) {
        std::string token;
        if (!(in >> token)) return false;
        std::string_view text(token);
        if (!text.empty() && text.front() == '+') {
            text.remove_prefix(1);
            if (text.empty() || text.front() == '-' || text.front() == '+') return false;
        }
        auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc{} && result.ptr == text.data() + text.size();
    }

    static bool checked_add(int64_t a, int64_t b, int64_t& out) {
        if ((b > 0 && a > std::numeric_limits<int64_t>::max() - b) ||
            (b < 0 && a < std::numeric_limits<int64_t>::min() - b)) {
            return false;
        }
        out = a + b;
        return true;
    }

    static bool checked_sub(int64_t a, int64_t b, int64_t& out) {
        if ((b < 0 && a > std::numeric_limits<int64_t>::max() + b) ||
            (b > 0 && a < std::numeric_limits<int64_t>::min() + b)) {
            return false;
        }
        out = a - b;
        return true;
    }

    static bool checked_mul(int64_t a, int64_t b, int64_t& out) {
        if (a == 0 || b == 0) { out = 0; return true; }
        if ((a == -1 && b == std::numeric_limits<int64_t>::min()) ||
            (b == -1 && a == std::numeric_limits<int64_t>::min())) {
            return false;
        }
        int64_t limit = ((a > 0) == (b > 0)) ? std::numeric_limits<int64_t>::max()
                                             : std::numeric_limits<int64_t>::min();
        if (a > 0) {
            if (b > 0 ? (a > limit / b) : (b < limit / a)) return false;
        } else {
            if (a < limit / b) return false;
        }
        out = a * b;
        return true;
    }

    static bool checked_neg(int64_t a, int64_t& out) {
        if (a == std::numeric_limits<int64_t>::min()) return false;
        out = -a;
        return true;
    }

    [[noreturn]] void runtime_error(const std::string& msg) const {
        std::ostringstream oss;
        oss << "Runtime error: " << msg << "\n";
        for (int i = static_cast<int>(frames_.size()) - 1; i >= 0; --i) {
            const auto& f = frames_[static_cast<size_t>(i)];
            size_t idx = f.ip > 0 ? f.ip - 1 : 0;
            int line = idx < f.chunk->lines.size() ? f.chunk->lines[idx] : -1;
            oss << "  [line " << line << "] in " << f.name << "\n";
        }
        throw std::runtime_error(oss.str());
    }

    const Function& validate_call(uint16_t fn_id, uint8_t argc,
                                  const std::vector<Function>& functions,
                                  CallFrame* frame, size_t ip) const {
        if (fn_id >= functions.size()) {
            frame->ip = ip;
            runtime_error("Invalid function id");
        }
        if (frames_.size() >= MAX_CALL_DEPTH) {
            frame->ip = ip;
            runtime_error("Stack overflow (max call depth exceeded)");
        }
        const Function& fn = functions[fn_id];
        if (argc != fn.arity) {
            frame->ip = ip;
            runtime_error("Function call arity mismatch");
        }
        if (stack_.size() < frame->base || stack_.size() - frame->base < fn.arity) {
            frame->ip = ip;
            runtime_error("Stack underflow on call");
        }
        return fn;
    }

    void run_switch(const std::vector<Function>& functions, std::istream& in, std::ostream& out) {
        std::vector<std::string> fn_names;
        if (trace_) {
            fn_names.reserve(functions.size());
            for (const auto& f : functions) fn_names.push_back(f.name);
        }

        CallFrame* frame = &frames_.back();
        const uint8_t* code = frame->chunk->code.data();
        size_t code_len = frame->chunk->code.size();
        const Value* consts = frame->chunk->constants().data();
        size_t const_len = frame->chunk->constants().size();
        size_t ip = frame->ip;

        auto finish = [&]() {
            frames_.clear();
            stack_.clear();
        };

        auto fail = [&](const std::string& msg) { frame->ip = ip; runtime_error(msg); };
        auto read_u8 = [&]() -> uint8_t {
            if (ip >= code_len) fail("Truncated u8 operand");
            return code[ip++];
        };
        auto read_u16 = [&]() -> uint16_t {
            if (ip + 2 > code_len) fail("Truncated u16 operand");
            uint16_t val = static_cast<uint16_t>((static_cast<uint16_t>(code[ip]) << 8) | code[ip + 1]);
            ip += 2;
            return val;
        };
        auto pop = [&]() -> Value {
            if (stack_.size() <= frame->base) fail("Stack underflow");
            Value v = stack_.back();
            stack_.pop_back();
            return v;
        };
        auto pop_int = [&]() -> int64_t {
            Value v = pop();
            if (!v.is_int()) fail("Type error: expected integer");
            return v.as_int();
        };
        auto pop_bool = [&]() -> bool {
            Value v = pop();
            if (!v.is_bool()) fail("Type error: expected boolean");
            return v.as_bool();
        };
        auto bin_checked = [&](auto fn) {
            int64_t b = pop_int(), a = pop_int(), res = 0;
            if (!fn(a, b, res)) fail("Integer overflow");
            stack_.push_back(Value::from_int(res));
        };

        while (ip < code_len) {
            if (trace_) {
                out << "          [" << frame->name << "] stack: ";
                for (const auto& v : stack_) out << "[" << v << "]";
                out << "\n";
                frame->chunk->disassemble_instruction(ip, out, &fn_names);
            }

            auto op = static_cast<OpCode>(code[ip++]);
            switch (op) {
                case OpCode::CONST: {
                    uint16_t idx = read_u16();
                    if (idx >= const_len) fail("Constant index out of bounds");
                    stack_.push_back(consts[idx]);
                    break;
                }
                case OpCode::TRUE:       stack_.push_back(Value::from_bool(true)); break;
                case OpCode::FALSE:      stack_.push_back(Value::from_bool(false)); break;
                case OpCode::NIL:        stack_.push_back(Value::nil()); break;
                case OpCode::POP:        (void)pop(); break;
                case OpCode::GET_LOCAL: {
                    uint16_t s = read_u16();
                    if (frame->base + s >= stack_.size()) fail("Local slot out of bounds");
                    stack_.push_back(stack_[frame->base + s]);
                    break;
                }
                case OpCode::SET_LOCAL: {
                    uint16_t s = read_u16();
                    Value val = pop();
                    if (frame->base + s >= stack_.size()) fail("Local slot out of bounds");
                    stack_[frame->base + s] = val;
                    break;
                }
                case OpCode::GET_GLOBAL: {
                    uint16_t s = read_u16();
                    if (s >= globals_.size()) fail("Global slot out of bounds");
                    if (!initialized_[s]) fail("Read of uninitialized global");
                    stack_.push_back(globals_[s]);
                    break;
                }
                case OpCode::SET_GLOBAL: {
                    uint16_t s = read_u16();
                    if (s >= globals_.size()) fail("Global slot out of bounds");
                    globals_[s] = pop();
                    initialized_[s] = true;
                    break;
                }

                case OpCode::ADD: bin_checked(checked_add); break;
                case OpCode::SUB: bin_checked(checked_sub); break;
                case OpCode::MUL: bin_checked(checked_mul); break;
                case OpCode::DIV: {
                    int64_t b = pop_int(), a = pop_int();
                    if (b == 0) fail("Division by zero");
                    if (a == std::numeric_limits<int64_t>::min() && b == -1) fail("Integer division overflow");
                    stack_.push_back(Value::from_int(a / b));
                    break;
                }
                case OpCode::MOD: {
                    int64_t b = pop_int(), a = pop_int();
                    if (b == 0) fail("Modulo by zero");
                    if (a == std::numeric_limits<int64_t>::min() && b == -1) fail("Integer modulo overflow");
                    stack_.push_back(Value::from_int(a % b));
                    break;
                }
                case OpCode::NEG: {
                    int64_t res = 0;
                    if (!checked_neg(pop_int(), res)) fail("Integer overflow");
                    stack_.push_back(Value::from_int(res));
                    break;
                }
                case OpCode::NOT: { stack_.push_back(Value::from_bool(!pop_bool())); break; }

                case OpCode::EQ:  { Value b = pop(), a = pop(); stack_.push_back(Value::from_bool(a == b)); break; }
                case OpCode::NEQ: { Value b = pop(), a = pop(); stack_.push_back(Value::from_bool(a != b)); break; }
                case OpCode::LT:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a < b)); break; }
                case OpCode::LE:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a <= b)); break; }
                case OpCode::GT:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a > b)); break; }
                case OpCode::GE:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a >= b)); break; }

                case OpCode::JMP: {
                    uint16_t off = read_u16();
                    if (off > code_len - ip) fail("Jump target out of bounds");
                    ip += off;
                    break;
                }
                case OpCode::JMP_IF_FALSE: {
                    uint16_t off = read_u16();
                    bool cond = pop_bool();
                    if (off > code_len - ip) fail("Jump target out of bounds");
                    if (!cond) ip += off;
                    break;
                }
                case OpCode::LOOP: {
                    uint16_t off = read_u16();
                    if (off > ip) fail("Invalid loop offset");
                    ip -= off;
                    break;
                }

                case OpCode::CALL: {
                    uint16_t fn_id = read_u16();
                    uint8_t argc = read_u8();
                    const Function& fn = validate_call(fn_id, argc, functions, frame, ip);
                    frame->ip = ip;
                    size_t new_base = stack_.size() - fn.arity;
                    frames_.push_back(CallFrame{&fn.chunk, 0, new_base, fn.name});
                    frame = &frames_.back();
                    code = frame->chunk->code.data();
                    code_len = frame->chunk->code.size();
                    consts = frame->chunk->constants().data();
                    const_len = frame->chunk->constants().size();
                    ip = 0;
                    break;
                }
                case OpCode::RET: {
                    Value result = pop();
                    size_t old_base = frame->base;
                    frames_.pop_back();
                    if (frames_.empty()) { finish(); return; }
                    stack_.resize(old_base);
                    stack_.push_back(result);
                    frame = &frames_.back();
                    code = frame->chunk->code.data();
                    code_len = frame->chunk->code.size();
                    consts = frame->chunk->constants().data();
                    const_len = frame->chunk->constants().size();
                    ip = frame->ip;
                    break;
                }
                case OpCode::INPUT: {
                    int64_t val = 0;
                    if (!read_integer(in, val)) fail("Invalid integer input");
                    stack_.push_back(Value::from_int(val));
                    break;
                }
                case OpCode::PRINT: out << pop() << "\n"; break;
                case OpCode::HALT:
                    if (frames_.size() != 1) fail("HALT inside a function");
                    finish(); return;
                default:            fail("Unknown opcode");
            }
        }
        if (frames_.size() != 1) fail("Function ended without RET");
        finish();
    }

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#ifdef __clang__
#pragma clang diagnostic ignored "-Wgnu-label-as-value"
#endif
    void run_threaded(const std::vector<Function>& functions, std::istream& in, std::ostream& out) {
        static void* const dispatch_table[] = {
            &&L_CONST, &&L_TRUE, &&L_FALSE, &&L_NIL, &&L_POP,
            &&L_GET_LOCAL, &&L_SET_LOCAL, &&L_GET_GLOBAL, &&L_SET_GLOBAL,
            &&L_ADD, &&L_SUB, &&L_MUL, &&L_DIV, &&L_MOD,
            &&L_NEG, &&L_NOT,
            &&L_EQ, &&L_NEQ, &&L_LT, &&L_LE, &&L_GT, &&L_GE,
            &&L_JMP, &&L_JMP_IF_FALSE, &&L_LOOP,
            &&L_CALL, &&L_RET,
            &&L_INPUT, &&L_PRINT, &&L_HALT
        };
        static_assert(sizeof(dispatch_table) / sizeof(dispatch_table[0]) ==
                      static_cast<size_t>(OpCode::HALT) + 1,
                      "Dispatch table size mismatch with OpCode enum");

        CallFrame* frame = &frames_.back();
        const uint8_t* code = frame->chunk->code.data();
        size_t code_len = frame->chunk->code.size();
        const Value* consts = frame->chunk->constants().data();
        size_t const_len = frame->chunk->constants().size();
        size_t ip = frame->ip;

        auto finish = [&]() {
            frames_.clear();
            stack_.clear();
        };

        auto fail = [&](const std::string& msg) { frame->ip = ip; runtime_error(msg); };
        auto read_u8 = [&]() -> uint8_t {
            if (ip >= code_len) fail("Truncated u8 operand");
            return code[ip++];
        };
        auto read_u16 = [&]() -> uint16_t {
            if (ip + 2 > code_len) fail("Truncated u16 operand");
            uint16_t val = static_cast<uint16_t>((static_cast<uint16_t>(code[ip]) << 8) | code[ip + 1]);
            ip += 2;
            return val;
        };
        auto pop = [&]() -> Value {
            if (stack_.size() <= frame->base) fail("Stack underflow");
            Value v = stack_.back();
            stack_.pop_back();
            return v;
        };
        auto pop_int = [&]() -> int64_t {
            Value v = pop();
            if (!v.is_int()) fail("Type error: expected integer");
            return v.as_int();
        };
        auto pop_bool = [&]() -> bool {
            Value v = pop();
            if (!v.is_bool()) fail("Type error: expected boolean");
            return v.as_bool();
        };
        auto bin_checked = [&](auto fn) {
            int64_t b = pop_int(), a = pop_int(), res = 0;
            if (!fn(a, b, res)) fail("Integer overflow");
            stack_.push_back(Value::from_int(res));
        };

#define DISPATCH()                                                                \
    do {                                                                          \
        if (ip >= code_len) {                                                     \
            if (frames_.size() != 1) fail("Function ended without RET");           \
            finish(); return;                                                     \
        }                                                                         \
        uint8_t cvm_op_ = code[ip++];                                             \
        if (cvm_op_ >= sizeof(dispatch_table) / sizeof(dispatch_table[0])) {      \
            fail("Unknown opcode");                                               \
        }                                                                         \
        goto *dispatch_table[cvm_op_];                                            \
    } while (0)

        DISPATCH();

        L_CONST: {
            uint16_t idx = read_u16();
            if (idx >= const_len) fail("Constant index out of bounds");
            stack_.push_back(consts[idx]);
            DISPATCH();
        }
        L_TRUE:       stack_.push_back(Value::from_bool(true)); DISPATCH();
        L_FALSE:      stack_.push_back(Value::from_bool(false)); DISPATCH();
        L_NIL:        stack_.push_back(Value::nil()); DISPATCH();
        L_POP:        (void)pop(); DISPATCH();
        L_GET_LOCAL: {
            uint16_t s = read_u16();
            if (frame->base + s >= stack_.size()) fail("Local slot out of bounds");
            stack_.push_back(stack_[frame->base + s]);
            DISPATCH();
        }
        L_SET_LOCAL: {
            uint16_t s = read_u16();
            Value val = pop();
            if (frame->base + s >= stack_.size()) fail("Local slot out of bounds");
            stack_[frame->base + s] = val;
            DISPATCH();
        }
        L_GET_GLOBAL: {
            uint16_t s = read_u16();
            if (s >= globals_.size()) fail("Global slot out of bounds");
            if (!initialized_[s]) fail("Read of uninitialized global");
            stack_.push_back(globals_[s]);
            DISPATCH();
        }
        L_SET_GLOBAL: {
            uint16_t s = read_u16();
            if (s >= globals_.size()) fail("Global slot out of bounds");
            globals_[s] = pop();
            initialized_[s] = true;
            DISPATCH();
        }

        L_ADD: bin_checked(checked_add); DISPATCH();
        L_SUB: bin_checked(checked_sub); DISPATCH();
        L_MUL: bin_checked(checked_mul); DISPATCH();
        L_DIV: {
            int64_t b = pop_int(), a = pop_int();
            if (b == 0) fail("Division by zero");
            if (a == std::numeric_limits<int64_t>::min() && b == -1) fail("Integer division overflow");
            stack_.push_back(Value::from_int(a / b));
            DISPATCH();
        }
        L_MOD: {
            int64_t b = pop_int(), a = pop_int();
            if (b == 0) fail("Modulo by zero");
            if (a == std::numeric_limits<int64_t>::min() && b == -1) fail("Integer modulo overflow");
            stack_.push_back(Value::from_int(a % b));
            DISPATCH();
        }
        L_NEG: {
            int64_t res = 0;
            if (!checked_neg(pop_int(), res)) fail("Integer overflow");
            stack_.push_back(Value::from_int(res));
            DISPATCH();
        }
        L_NOT: { stack_.push_back(Value::from_bool(!pop_bool())); DISPATCH(); }

        L_EQ:  { Value b = pop(), a = pop(); stack_.push_back(Value::from_bool(a == b)); DISPATCH(); }
        L_NEQ: { Value b = pop(), a = pop(); stack_.push_back(Value::from_bool(a != b)); DISPATCH(); }
        L_LT:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a < b)); DISPATCH(); }
        L_LE:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a <= b)); DISPATCH(); }
        L_GT:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a > b)); DISPATCH(); }
        L_GE:  { int64_t b = pop_int(), a = pop_int(); stack_.push_back(Value::from_bool(a >= b)); DISPATCH(); }

        L_JMP: {
            uint16_t off = read_u16();
            if (off > code_len - ip) fail("Jump target out of bounds");
            ip += off;
            DISPATCH();
        }
        L_JMP_IF_FALSE: {
            uint16_t off = read_u16();
            bool cond = pop_bool();
            if (off > code_len - ip) fail("Jump target out of bounds");
            if (!cond) ip += off;
            DISPATCH();
        }
        L_LOOP: {
            uint16_t off = read_u16();
            if (off > ip) fail("Invalid loop offset");
            ip -= off;
            DISPATCH();
        }

        L_CALL: {
            uint16_t fn_id = read_u16();
            uint8_t argc = read_u8();
            const Function& fn = validate_call(fn_id, argc, functions, frame, ip);
            frame->ip = ip;
            size_t new_base = stack_.size() - fn.arity;
            frames_.push_back(CallFrame{&fn.chunk, 0, new_base, fn.name});
            frame = &frames_.back();
            code = frame->chunk->code.data();
            code_len = frame->chunk->code.size();
            consts = frame->chunk->constants().data();
            const_len = frame->chunk->constants().size();
            ip = 0;
            DISPATCH();
        }
        L_RET: {
            Value result = pop();
            size_t old_base = frame->base;
            frames_.pop_back();
            if (frames_.empty()) { finish(); return; }
            stack_.resize(old_base);
            stack_.push_back(result);
            frame = &frames_.back();
            code = frame->chunk->code.data();
            code_len = frame->chunk->code.size();
            consts = frame->chunk->constants().data();
            const_len = frame->chunk->constants().size();
            ip = frame->ip;
            DISPATCH();
        }
        L_INPUT: {
            int64_t val = 0;
            if (!read_integer(in, val)) fail("Invalid integer input");
            stack_.push_back(Value::from_int(val));
            DISPATCH();
        }
        L_PRINT: out << pop() << "\n"; DISPATCH();
        L_HALT:
            if (frames_.size() != 1) fail("HALT inside a function");
            finish(); return;

#undef DISPATCH
    }
#pragma GCC diagnostic pop
#endif
};

} // namespace cvm
