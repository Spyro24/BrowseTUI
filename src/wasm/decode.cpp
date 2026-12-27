#include "wasm/wasm.hpp"

#include <cstring>
#include <limits>
#include <utility>

namespace btui::wasm {
namespace {

constexpr uint32_t kMaxTypes = 1'000'000;
constexpr uint32_t kMaxFuncs = 1'000'000;
constexpr uint32_t kMaxLocals = 50'000;
constexpr uint32_t kMaxParams = 1'000;
constexpr uint32_t kMaxResults = 1'000;
constexpr uint32_t kMaxMemoryPages = 65536;

class Reader {
 public:
  Reader(std::string_view data, std::string& err) : data_(data), err_(err) {}

  bool eof() const { return pos_ == data_.size(); }
  size_t pos() const { return pos_; }
  size_t remaining() const { return data_.size() - pos_; }

  bool u8(uint8_t& out) {
    if (pos_ >= data_.size()) return fail("unexpected end of input");
    out = static_cast<uint8_t>(data_[pos_++]);
    return true;
  }

  bool bytes(size_t n, std::string_view& out) {
    if (n > remaining()) return fail("unexpected end of input");
    out = data_.substr(pos_, n);
    pos_ += n;
    return true;
  }

  bool u32(uint32_t& out) {
    uint64_t v = 0;
    for (int i = 0; i < 5; ++i) {
      uint8_t b = 0;
      if (!u8(b)) return false;
      const uint64_t low = static_cast<uint64_t>(b & 0x7Fu);
      if (i == 4 && (low & ~0x0Full) != 0) return fail("integer representation too long");
      v |= low << (7 * i);
      if ((b & 0x80u) == 0) {
        out = static_cast<uint32_t>(v);
        return true;
      }
    }
    return fail("integer representation too long");
  }

  bool u64(uint64_t& out) {
    uint64_t v = 0;
    for (int i = 0; i < 10; ++i) {
      uint8_t b = 0;
      if (!u8(b)) return false;
      const uint64_t low = static_cast<uint64_t>(b & 0x7Fu);
      if (i == 9 && (low & ~0x01ull) != 0) return fail("integer representation too long");
      v |= low << (7 * i);
      if ((b & 0x80u) == 0) {
        out = v;
        return true;
      }
    }
    return fail("integer representation too long");
  }

  template <typename T, int kBits, int kMaxBytes>
  bool sleb(T& out) {
    uint64_t v = 0;
    int shift = 0;
    for (int i = 0; i < kMaxBytes; ++i) {
      uint8_t b = 0;
      if (!u8(b)) return false;
      const uint64_t low = static_cast<uint64_t>(b & 0x7Fu);
      if (i == kMaxBytes - 1) {
        const int used = kBits - shift;
        const uint64_t mask = (1ull << used) - 1;
        const uint64_t sign = 1ull << (used - 1);
        const bool neg = (low & sign) != 0;
        const uint64_t extra = low & ~mask;
        const uint64_t expect = neg ? (~mask & 0x7Full) : 0;
        if (extra != expect) return fail("integer too large");
        if ((b & 0x80u) != 0) return fail("integer representation too long");
        v |= (low & mask) << shift;
        if constexpr (kBits < 64) {
          if (neg) v |= ~0ull << kBits;
        }
        out = static_cast<T>(static_cast<int64_t>(v));
        return true;
      }
      v |= low << shift;
      shift += 7;
      if ((b & 0x80u) == 0) {
        if (shift < kBits && (b & 0x40u) != 0) v |= ~0ull << shift;
        out = static_cast<T>(static_cast<int64_t>(v));
        return true;
      }
    }
    return fail("integer representation too long");
  }

  bool s32(int32_t& out) { return sleb<int32_t, 32, 5>(out); }
  bool s64(int64_t& out) { return sleb<int64_t, 64, 10>(out); }
  bool s33(int64_t& out) { return sleb<int64_t, 33, 5>(out); }

  bool raw_u32(uint32_t& out) {
    std::string_view b;
    if (!bytes(4, b)) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(b.data());
    out = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
          (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    return true;
  }

  bool raw_u64(uint64_t& out) {
    std::string_view b;
    if (!bytes(8, b)) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(b.data());
    out = 0;
    for (int i = 0; i < 8; ++i) out |= static_cast<uint64_t>(p[i]) << (8 * i);
    return true;
  }

  bool name(std::string& out) {
    uint32_t n = 0;
    if (!u32(n)) return false;
    std::string_view s;
    if (!bytes(n, s)) return false;
    if (!valid_utf8(s)) return fail("malformed UTF-8 encoding");
    out.assign(s.data(), s.size());
    return true;
  }

  bool fail(const std::string& msg) {
    if (err_.empty()) err_ = msg + " at byte " + std::to_string(pos_);
    return false;
  }

 private:
  static bool valid_utf8(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
      const auto c = static_cast<unsigned char>(s[i]);
      if (c < 0x80) {
        ++i;
        continue;
      }
      size_t n = 0;
      uint32_t cp = 0;
      if ((c & 0xE0) == 0xC0) {
        n = 1;
        cp = c & 0x1Fu;
        if (cp < 2) return false;
      } else if ((c & 0xF0) == 0xE0) {
        n = 2;
        cp = c & 0x0Fu;
      } else if ((c & 0xF8) == 0xF0) {
        n = 3;
        cp = c & 0x07u;
        if (cp > 4) return false;
      } else {
        return false;
      }
      if (i + n >= s.size()) return false;
      for (size_t k = 1; k <= n; ++k) {
        const auto cc = static_cast<unsigned char>(s[i + k]);
        if ((cc & 0xC0) != 0x80) return false;
        cp = (cp << 6) | (cc & 0x3Fu);
      }
      if (n == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
      if (n == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
      i += n + 1;
    }
    return true;
  }

  std::string_view data_;
  std::string& err_;
  size_t pos_ = 0;
};

bool read_valtype(Reader& r, ValType& out, std::string& err) {
  uint8_t b = 0;
  if (!r.u8(b)) return false;
  switch (b) {
    case 0x7F: out = ValType::I32; return true;
    case 0x7E: out = ValType::I64; return true;
    case 0x7D: out = ValType::F32; return true;
    case 0x7C: out = ValType::F64; return true;
    case 0x70: out = ValType::FuncRef; return true;
    case 0x6F: out = ValType::ExternRef; return true;
    default:
      err = "invalid value type 0x" + std::to_string(static_cast<unsigned>(b));
      return false;
  }
}

bool read_reftype(Reader& r, ValType& out, std::string& err) {
  ValType t = ValType::Void;
  if (!read_valtype(r, t, err)) return false;
  if (!is_ref(t)) {
    err = "invalid reference type";
    return false;
  }
  out = t;
  return true;
}

bool read_limits(Reader& r, Limits& out, uint64_t max_limit, std::string& err) {
  uint8_t flags = 0;
  if (!r.u8(flags)) return false;
  if (flags != 0 && flags != 1) {
    r.fail("unsupported limits flags");
    return false;
  }
  uint32_t min = 0;
  if (!r.u32(min)) return false;
  out.min = min;
  out.has_max = flags == 1;
  if (out.has_max) {
    uint32_t max = 0;
    if (!r.u32(max)) return false;
    out.max = max;
  }
  (void)err;
  if (out.min > max_limit) {
    r.fail("limits minimum too large");
    return false;
  }
  if (out.has_max && (out.max > max_limit || out.max < out.min)) {
    r.fail("limits maximum invalid");
    return false;
  }
  return true;
}

bool read_memtype(Reader& r, MemoryType& out) {
  uint8_t flags = 0;
  if (!r.u8(flags)) return false;
  if (flags > 3) {
    r.fail("unsupported memory limits flags");
    return false;
  }
  out.shared = (flags & 2) != 0;
  out.limits.has_max = (flags & 1) != 0;
  uint32_t min = 0;
  if (!r.u32(min)) return false;
  out.limits.min = min;
  if (out.limits.has_max) {
    uint32_t max = 0;
    if (!r.u32(max)) return false;
    out.limits.max = max;
  }
  if (out.shared && !out.limits.has_max) {
    r.fail("shared memory requires a maximum");
    return false;
  }
  if (out.limits.min > kMaxMemoryPages) {
    r.fail("memory size must be at most 65536 pages");
    return false;
  }
  if (out.limits.has_max && (out.limits.max > kMaxMemoryPages || out.limits.max < out.limits.min)) {
    r.fail("memory maximum invalid");
    return false;
  }
  return true;
}

bool read_globaltype(Reader& r, GlobalType& out, std::string& err) {
  if (!read_valtype(r, out.type, err)) return false;
  uint8_t mut = 0;
  if (!r.u8(mut)) return false;
  if (mut > 1) {
    r.fail("malformed mutability");
    return false;
  }
  out.mut = mut == 1;
  return true;
}

bool decode_expr(Reader& r, std::vector<Instr>& out, std::string& err) {
  struct Open {
    uint32_t index;
    Op op;
  };
  std::vector<Open> stack;
  for (;;) {
    uint8_t b = 0;
    if (!r.u8(b)) return false;
    if (b == 0x0B) {
      if (stack.empty()) return true;
      const Open top = stack.back();
      stack.pop_back();
      Instr end;
      end.op = Op::End;
      const uint32_t end_idx = static_cast<uint32_t>(out.size());
      out.push_back(end);
      Instr& opener = out[top.index];
      if (opener.op == Op::Try) {
        opener.match = end_idx;
        for (uint32_t ci : opener.labels) out[ci].match = end_idx;
      } else {
        opener.match = end_idx;
        if (opener.match2 != kNoIndex) out[opener.match2].match = end_idx;
        else opener.match2 = end_idx;
      }
      continue;
    }
    if (b == 0x07 || b == 0x19) {
      if (stack.empty() || stack.back().op != Op::Try) {
        err = "catch without matching try";
        return false;
      }
      const uint32_t try_idx = stack.back().index;
      if (!out[try_idx].labels.empty() && out[out[try_idx].labels.back()].op == Op::CatchAll) {
        err = "catch after catch_all";
        return false;
      }
      Instr e;
      if (b == 0x07) {
        e.op = Op::Catch;
        uint32_t tag = 0;
        if (!r.u32(tag)) return false;
        e.a = tag;
      } else {
        e.op = Op::CatchAll;
      }
      e.match = kNoIndex;
      const uint32_t ci = static_cast<uint32_t>(out.size());
      out.push_back(e);
      out[try_idx].labels.push_back(ci);
      continue;
    }
    if (b == 0x18) {
      if (stack.empty() || stack.back().op != Op::Try) {
        err = "delegate without matching try";
        return false;
      }
      if (!out[stack.back().index].labels.empty()) {
        err = "delegate cannot follow catch";
        return false;
      }
      uint32_t d = 0;
      if (!r.u32(d)) return false;
      Instr e;
      e.op = Op::Delegate;
      e.a = d;
      const uint32_t di = static_cast<uint32_t>(out.size());
      out.push_back(e);
      out[stack.back().index].match = di;
      stack.pop_back();
      continue;
    }
    if (b == 0x05) {
      if (stack.empty() || stack.back().op != Op::If) {
        err = "else without matching if";
        return false;
      }
      const uint32_t if_idx = stack.back().index;
      if (out[if_idx].match2 != kNoIndex) {
        err = "duplicate else";
        return false;
      }
      Instr e;
      e.op = Op::Else;
      const uint32_t else_idx = static_cast<uint32_t>(out.size());
      out.push_back(e);
      out[if_idx].match2 = else_idx;
      continue;
    }
    Instr ins;
    ins.op = static_cast<Op>(b);
    switch (b) {
      case 0x02:
      case 0x03:
      case 0x04:
      case 0x06: {
        int64_t bt = 0;
        if (!r.s33(bt)) return false;
        if (bt < 0) {
          switch (bt) {
            case -64: ins.val = ValType::Void; break;
            case -1: ins.val = ValType::I32; break;
            case -2: ins.val = ValType::I64; break;
            case -3: ins.val = ValType::F32; break;
            case -4: ins.val = ValType::F64; break;
            case -16: ins.val = ValType::FuncRef; break;
            case -17: ins.val = ValType::ExternRef; break;
            default:
              err = "invalid block type";
              return false;
          }
        } else {
          ins.type_index = static_cast<uint32_t>(bt);
        }
        ins.match = kNoIndex;
        ins.match2 = kNoIndex;
        const uint32_t idx = static_cast<uint32_t>(out.size());
        out.push_back(ins);
        stack.push_back(Open{idx, ins.op});
        continue;
      }
      case 0x08:
      case 0x09:
      case 0x0C:
      case 0x0D:
      case 0x10:
      case 0x12:
      case 0x20:
      case 0x21:
      case 0x22:
      case 0x23:
      case 0x24:
      case 0x25:
      case 0x26:
      case 0x3F:
      case 0x40:
      case 0xD2: {
        uint32_t v = 0;
        if (!r.u32(v)) return false;
        ins.a = v;
        break;
      }
      case 0x0E: {
        uint32_t n = 0;
        if (!r.u32(n)) return false;
        if (n > 100000) {
          r.fail("br_table too large");
          return false;
        }
        ins.labels.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          uint32_t v = 0;
          if (!r.u32(v)) return false;
          ins.labels[i] = v;
        }
        uint32_t def = 0;
        if (!r.u32(def)) return false;
        ins.b = def;
        break;
      }
      case 0x11:
      case 0x13: {
        uint32_t ty = 0, tab = 0;
        if (!r.u32(ty) || !r.u32(tab)) return false;
        ins.a = ty;
        ins.b = tab;
        break;
      }
      case 0x1C: {
        uint32_t n = 0;
        if (!r.u32(n)) return false;
        if (n != 1) {
          r.fail("invalid select type vector");
          return false;
        }
        if (!read_valtype(r, ins.val, err)) return false;
        break;
      }
      case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D:
      case 0x2E: case 0x2F: case 0x30: case 0x31: case 0x32: case 0x33:
      case 0x34: case 0x35: case 0x36: case 0x37: case 0x38: case 0x39:
      case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: {
        uint32_t flags = 0, offset = 0, memidx = 0;
        if (!r.u32(flags)) return false;
        if ((flags & 0x40u) != 0) {
          if (!r.u32(memidx)) return false;
        }
        if (!r.u32(offset)) return false;
        const uint32_t align = flags & ~0x40u;
        if (align >= 64) {
          r.fail("unsupported memory access flags");
          return false;
        }
        ins.a = align;
        ins.b = memidx;
        ins.imm = offset;
        break;
      }
      case 0x41: {
        int32_t v = 0;
        if (!r.s32(v)) return false;
        ins.imm = static_cast<uint32_t>(v);
        break;
      }
      case 0x42: {
        int64_t v = 0;
        if (!r.s64(v)) return false;
        ins.imm = static_cast<uint64_t>(v);
        break;
      }
      case 0x43: {
        uint32_t v = 0;
        if (!r.raw_u32(v)) return false;
        ins.imm = v;
        break;
      }
      case 0x44: {
        uint64_t v = 0;
        if (!r.raw_u64(v)) return false;
        ins.imm = v;
        break;
      }
      case 0xD0: {
        if (!read_reftype(r, ins.val, err)) return false;
        break;
      }
      case 0xD1:
        break;
      case 0xFC: {
        uint32_t sub = 0;
        if (!r.u32(sub)) return false;
        if (sub > 17) {
          r.fail("illegal 0xFC opcode");
          return false;
        }
        ins.op = static_cast<Op>(0xFC00u + sub);
        if (sub == 8 || sub == 12) {
          uint32_t x = 0, y = 0;
          if (!r.u32(x) || !r.u32(y)) return false;
          ins.a = x;
          ins.b = y;
        } else if (sub == 9 || sub == 10 || sub == 11 || sub == 13 || sub == 14 || sub == 15 ||
                   sub == 16 || sub == 17) {
          uint32_t x = 0;
          if (sub == 10 || sub == 14) {
            uint32_t y = 0;
            if (!r.u32(x) || !r.u32(y)) return false;
            ins.a = x;
            ins.b = y;
          } else {
            if (!r.u32(x)) return false;
            ins.a = x;
          }
        }
        break;
      }
      default: {
        const bool valid =
            (b >= 0x0F && b <= 0x13) || (b >= 0x1A && b <= 0x1C) ||
            (b >= 0x45 && b <= 0xC4) || b == 0x1B || b == 0x00 || b == 0x01 ||
            (b >= 0x0B && b <= 0x0E);
        if (!valid) {
          err = "illegal opcode 0x" + std::to_string(static_cast<unsigned>(b));
          return false;
        }
        break;
      }
    }
    out.push_back(std::move(ins));
  }
}

bool read_vec_valtypes(Reader& r, std::vector<ValType>& out, uint32_t max_n, std::string& err) {
  uint32_t n = 0;
  if (!r.u32(n)) return false;
  if (n > max_n) {
    r.fail("value type vector too large");
    return false;
  }
  out.resize(n);
  for (uint32_t i = 0; i < n; ++i) {
    if (!read_valtype(r, out[i], err)) return false;
  }
  return true;
}

bool read_elem_funcs(Reader& r, std::vector<std::vector<Instr>>& out) {
  uint32_t n = 0;
  if (!r.u32(n)) return false;
  if (n > 10'000'000) {
    r.fail("element segment too large");
    return false;
  }
  out.resize(n);
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t idx = 0;
    if (!r.u32(idx)) return false;
    Instr ins;
    ins.op = Op::RefFunc;
    ins.a = idx;
    out[i].push_back(ins);
  }
  return true;
}

bool read_elem_exprs(Reader& r, std::vector<std::vector<Instr>>& out, std::string& err) {
  uint32_t n = 0;
  if (!r.u32(n)) return false;
  if (n > 10'000'000) {
    r.fail("element segment too large");
    return false;
  }
  out.resize(n);
  for (uint32_t i = 0; i < n; ++i) {
    if (!decode_expr(r, out[i], err)) return false;
  }
  return true;
}

int section_order(uint8_t id) {
  switch (id) {
    case 1: return 1;
    case 2: return 2;
    case 3: return 3;
    case 4: return 4;
    case 5: return 5;
    case 13: return 6;
    case 6: return 7;
    case 7: return 8;
    case 8: return 9;
    case 9: return 10;
    case 12: return 11;
    case 10: return 12;
    case 11: return 13;
    default: return -1;
  }
}

}  // namespace

Value Value::f32(float v) {
  Value x;
  x.type = ValType::F32;
  uint32_t b = 0;
  std::memcpy(&b, &v, 4);
  x.bits = b;
  return x;
}

Value Value::f64(double v) {
  Value x;
  x.type = ValType::F64;
  uint64_t b = 0;
  std::memcpy(&b, &v, 8);
  x.bits = b;
  return x;
}

float Value::as_f32() const {
  const uint32_t b = static_cast<uint32_t>(bits);
  float v = 0.0f;
  std::memcpy(&v, &b, 4);
  return v;
}

double Value::as_f64() const {
  double v = 0.0;
  std::memcpy(&v, &bits, 8);
  return v;
}

bool decode(std::string_view bytes, Module& out, std::string& err) {
  out = Module{};
  err.clear();
  Reader r(bytes, err);
  std::string_view magic;
  if (!r.bytes(4, magic) || magic != std::string_view("\0asm", 4)) {
    if (err.empty()) err = "magic header not detected";
    return false;
  }
  uint32_t version = 0;
  if (!r.raw_u32(version) || version != 1) {
    if (err.empty()) err = "unknown binary version";
    return false;
  }
  int last_order = 0;
  while (!r.eof()) {
    uint8_t id = 0;
    if (!r.u8(id)) return false;
    uint32_t size = 0;
    if (!r.u32(size)) return false;
    std::string_view payload;
    if (!r.bytes(size, payload)) {
      if (err.empty()) r.fail("section extends past end");
      return false;
    }
    if (id == 0) continue;
    const int order = section_order(id);
    if (order < 0) {
      err = "malformed section id";
      return false;
    }
    if (order <= last_order) {
      err = "junk after last section / section out of order";
      return false;
    }
    last_order = order;
    Reader sr(payload, err);
    switch (id) {
      case 1: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > kMaxTypes) {
          sr.fail("too many types");
          return false;
        }
        out.types.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          uint8_t form = 0;
          if (!sr.u8(form) || form != 0x60) {
            if (err.empty()) sr.fail("expected functype");
            return false;
          }
          if (!read_vec_valtypes(sr, out.types[i].params, kMaxParams, err)) return false;
          if (!read_vec_valtypes(sr, out.types[i].results, kMaxResults, err)) return false;
        }
        break;
      }
      case 2: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many imports");
          return false;
        }
        out.imports.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          Import& imp = out.imports[i];
          if (!sr.name(imp.module) || !sr.name(imp.name)) return false;
          if (!sr.u8(imp.kind) || imp.kind > 4) {
            if (err.empty()) sr.fail("malformed import kind");
            return false;
          }
          switch (imp.kind) {
            case 0:
              if (!sr.u32(imp.type_index)) return false;
              break;
            case 1:
              if (!read_reftype(sr, imp.table.elem, err)) return false;
              if (!read_limits(sr, imp.table.limits, 0xFFFFFFFFull, err)) return false;
              break;
            case 2:
              if (!read_memtype(sr, imp.memory)) return false;
              break;
            case 3:
              if (!read_globaltype(sr, imp.global, err)) return false;
              break;
            case 4: {
              uint8_t attr = 0;
              if (!sr.u8(attr) || attr != 0) {
                if (err.empty()) sr.fail("invalid tag attribute");
                return false;
              }
              if (!sr.u32(imp.type_index)) return false;
              break;
            }
            default:
              break;
          }
        }
        break;
      }
      case 3: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > kMaxFuncs) {
          sr.fail("too many functions");
          return false;
        }
        out.func_types.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          if (!sr.u32(out.func_types[i])) return false;
        }
        break;
      }
      case 4: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many tables");
          return false;
        }
        out.tables.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          if (!read_reftype(sr, out.tables[i].elem, err)) return false;
          if (!read_limits(sr, out.tables[i].limits, 0xFFFFFFFFull, err)) return false;
        }
        break;
      }
      case 5: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many memories");
          return false;
        }
        out.memories.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          if (!read_memtype(sr, out.memories[i])) return false;
        }
        break;
      }
      case 6: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many globals");
          return false;
        }
        out.globals.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          if (!read_globaltype(sr, out.globals[i].type, err)) return false;
          if (!decode_expr(sr, out.globals[i].init, err)) return false;
        }
        break;
      }
      case 7: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many exports");
          return false;
        }
        out.exports.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          if (!sr.name(out.exports[i].name)) return false;
          if (!sr.u8(out.exports[i].kind) || out.exports[i].kind > 4) {
            if (err.empty()) sr.fail("malformed export kind");
            return false;
          }
          if (!sr.u32(out.exports[i].index)) return false;
        }
        break;
      }
      case 8: {
        if (!sr.u32(out.start)) return false;
        out.has_start = true;
        break;
      }
      case 9: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many element segments");
          return false;
        }
        out.elems.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          ElemSegment& seg = out.elems[i];
          uint32_t flags = 0;
          if (!sr.u32(flags)) return false;
          switch (flags) {
            case 0:
              if (!decode_expr(sr, seg.offset, err)) return false;
              if (!read_elem_funcs(sr, seg.init)) return false;
              break;
            case 1: {
              uint8_t ek = 0;
              if (!sr.u8(ek) || ek != 0) {
                if (err.empty()) sr.fail("invalid elemkind");
                return false;
              }
              seg.passive = true;
              if (!read_elem_funcs(sr, seg.init)) return false;
              break;
            }
            case 2: {
              if (!sr.u32(seg.table_index)) return false;
              if (!decode_expr(sr, seg.offset, err)) return false;
              uint8_t ek = 0;
              if (!sr.u8(ek) || ek != 0) {
                if (err.empty()) sr.fail("invalid elemkind");
                return false;
              }
              if (!read_elem_funcs(sr, seg.init)) return false;
              break;
            }
            case 3: {
              uint8_t ek = 0;
              if (!sr.u8(ek) || ek != 0) {
                if (err.empty()) sr.fail("invalid elemkind");
                return false;
              }
              seg.declarative = true;
              if (!read_elem_funcs(sr, seg.init)) return false;
              break;
            }
            case 4:
              if (!decode_expr(sr, seg.offset, err)) return false;
              if (!read_elem_exprs(sr, seg.init, err)) return false;
              break;
            case 5:
              if (!read_reftype(sr, seg.ref_type, err)) return false;
              seg.passive = true;
              if (!read_elem_exprs(sr, seg.init, err)) return false;
              break;
            case 6:
              if (!sr.u32(seg.table_index)) return false;
              if (!decode_expr(sr, seg.offset, err)) return false;
              if (!read_reftype(sr, seg.ref_type, err)) return false;
              if (!read_elem_exprs(sr, seg.init, err)) return false;
              break;
            case 7:
              if (!read_reftype(sr, seg.ref_type, err)) return false;
              seg.declarative = true;
              if (!read_elem_exprs(sr, seg.init, err)) return false;
              break;
            default:
              sr.fail("malformed element segment flags");
              return false;
          }
        }
        break;
      }
      case 10: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > kMaxFuncs) {
          sr.fail("too many code bodies");
          return false;
        }
        if (n != out.func_types.size()) {
          sr.fail("function and code section have inconsistent lengths");
          return false;
        }
        out.codes.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          uint32_t body_size = 0;
          if (!sr.u32(body_size)) return false;
          std::string_view body;
          if (!sr.bytes(body_size, body)) return false;
          Reader br(body, err);
          uint32_t local_groups = 0;
          if (!br.u32(local_groups)) return false;
          if (local_groups > kMaxLocals) {
            br.fail("too many local declarations");
            return false;
          }
          FuncBody& fb = out.codes[i];
          for (uint32_t g = 0; g < local_groups; ++g) {
            uint32_t count = 0;
            ValType t = ValType::I32;
            if (!br.u32(count) || !read_valtype(br, t, err)) return false;
            if (count > kMaxLocals || fb.locals.size() + count > kMaxLocals) {
              br.fail("too many locals");
              return false;
            }
            fb.locals.insert(fb.locals.end(), count, t);
          }
          if (!decode_expr(br, fb.code, err)) return false;
          if (!br.eof()) {
            if (err.empty()) br.fail("unexpected bytes after function body");
            return false;
          }
        }
        break;
      }
      case 12: {
        if (!sr.u32(out.data_count)) return false;
        out.has_data_count = true;
        break;
      }
      case 13: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many tags");
          return false;
        }
        out.tags.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          uint8_t attr = 0;
          if (!sr.u8(attr) || attr != 0) {
            if (err.empty()) sr.fail("invalid tag attribute");
            return false;
          }
          if (!sr.u32(out.tags[i])) return false;
        }
        break;
      }
      case 11: {
        uint32_t n = 0;
        if (!sr.u32(n)) return false;
        if (n > 1'000'000) {
          sr.fail("too many data segments");
          return false;
        }
        out.data.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
          DataSegment& seg = out.data[i];
          uint32_t flags = 0;
          if (!sr.u32(flags)) return false;
          if (flags == 0) {
            if (!decode_expr(sr, seg.offset, err)) return false;
          } else if (flags == 1) {
            seg.passive = true;
          } else if (flags == 2) {
            if (!sr.u32(seg.memory_index)) return false;
            if (!decode_expr(sr, seg.offset, err)) return false;
          } else {
            sr.fail("malformed data segment flags");
            return false;
          }
          uint32_t len = 0;
          if (!sr.u32(len)) return false;
          std::string_view data;
          if (!sr.bytes(len, data)) return false;
          seg.bytes.assign(data.begin(), data.end());
        }
        break;
      }
      default:
        break;
    }
    if (!sr.eof()) {
      if (err.empty()) sr.fail("section size mismatch");
      return false;
    }
  }
  return true;
}

const Export* find_export(const Module& mod, std::string_view name) {
  for (const Export& e : mod.exports) {
    if (e.name == name) return &e;
  }
  return nullptr;
}

}  // namespace btui::wasm
