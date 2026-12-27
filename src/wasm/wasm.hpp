#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace btui::wasm {

constexpr uint32_t kNoIndex = 0xFFFFFFFFu;
constexpr uint32_t kPageSize = 65536;

struct Instance;
struct FunctionRef;

enum class ValType : uint8_t {
  Void = 0x40,
  I32 = 0x7F,
  I64 = 0x7E,
  F32 = 0x7D,
  F64 = 0x7C,
  FuncRef = 0x70,
  ExternRef = 0x6F,
};

inline bool is_num(ValType t) {
  return t == ValType::I32 || t == ValType::I64 || t == ValType::F32 || t == ValType::F64;
}
inline bool is_ref(ValType t) { return t == ValType::FuncRef || t == ValType::ExternRef; }

// Core MVP opcodes use their binary encoding; 0xFC-prefixed instructions are
// represented as 0xFC00 + sub-opcode.
enum class Op : uint16_t {
  Unreachable = 0x00, Nop = 0x01, Block = 0x02, Loop = 0x03, If = 0x04, Else = 0x05,
  Try = 0x06, Catch = 0x07, Throw = 0x08, Rethrow = 0x09, End = 0x0B, Br = 0x0C, BrIf = 0x0D,
  BrTable = 0x0E, Return = 0x0F, Call = 0x10, CallIndirect = 0x11, ReturnCall = 0x12,
  ReturnCallIndirect = 0x13, Delegate = 0x18, CatchAll = 0x19,
  Drop = 0x1A, Select = 0x1B, SelectT = 0x1C,
  LocalGet = 0x20, LocalSet = 0x21, LocalTee = 0x22, GlobalGet = 0x23, GlobalSet = 0x24,
  TableGet = 0x25, TableSet = 0x26,
  I32Load = 0x28, I64Load = 0x29, F32Load = 0x2A, F64Load = 0x2B,
  I32Load8S = 0x2C, I32Load8U = 0x2D, I32Load16S = 0x2E, I32Load16U = 0x2F,
  I64Load8S = 0x30, I64Load8U = 0x31, I64Load16S = 0x32, I64Load16U = 0x33,
  I64Load32S = 0x34, I64Load32U = 0x35,
  I32Store = 0x36, I64Store = 0x37, F32Store = 0x38, F64Store = 0x39,
  I32Store8 = 0x3A, I32Store16 = 0x3B, I64Store8 = 0x3C, I64Store16 = 0x3D, I64Store32 = 0x3E,
  MemorySize = 0x3F, MemoryGrow = 0x40,
  I32Const = 0x41, I64Const = 0x42, F32Const = 0x43, F64Const = 0x44,
  I32Eqz = 0x45, I32Eq = 0x46, I32Ne = 0x47, I32LtS = 0x48, I32LtU = 0x49,
  I32GtS = 0x4A, I32GtU = 0x4B, I32LeS = 0x4C, I32LeU = 0x4D, I32GeS = 0x4E, I32GeU = 0x4F,
  I64Eqz = 0x50, I64Eq = 0x51, I64Ne = 0x52, I64LtS = 0x53, I64LtU = 0x54,
  I64GtS = 0x55, I64GtU = 0x56, I64LeS = 0x57, I64LeU = 0x58, I64GeS = 0x59, I64GeU = 0x5A,
  F32Eq = 0x5B, F32Ne = 0x5C, F32Lt = 0x5D, F32Gt = 0x5E, F32Le = 0x5F, F32Ge = 0x60,
  F64Eq = 0x61, F64Ne = 0x62, F64Lt = 0x63, F64Gt = 0x64, F64Le = 0x65, F64Ge = 0x66,
  I32Clz = 0x67, I32Ctz = 0x68, I32Popcnt = 0x69, I32Add = 0x6A, I32Sub = 0x6B,
  I32Mul = 0x6C, I32DivS = 0x6D, I32DivU = 0x6E, I32RemS = 0x6F, I32RemU = 0x70,
  I32And = 0x71, I32Or = 0x72, I32Xor = 0x73, I32Shl = 0x74, I32ShrS = 0x75,
  I32ShrU = 0x76, I32Rotl = 0x77, I32Rotr = 0x78,
  I64Clz = 0x79, I64Ctz = 0x7A, I64Popcnt = 0x7B, I64Add = 0x7C, I64Sub = 0x7D,
  I64Mul = 0x7E, I64DivS = 0x7F, I64DivU = 0x80, I64RemS = 0x81, I64RemU = 0x82,
  I64And = 0x83, I64Or = 0x84, I64Xor = 0x85, I64Shl = 0x86, I64ShrS = 0x87,
  I64ShrU = 0x88, I64Rotl = 0x89, I64Rotr = 0x8A,
  F32Abs = 0x8B, F32Neg = 0x8C, F32Ceil = 0x8D, F32Floor = 0x8E, F32Trunc = 0x8F,
  F32Nearest = 0x90, F32Sqrt = 0x91, F32Add = 0x92, F32Sub = 0x93, F32Mul = 0x94,
  F32Div = 0x95, F32Min = 0x96, F32Max = 0x97, F32Copysign = 0x98,
  F64Abs = 0x99, F64Neg = 0x9A, F64Ceil = 0x9B, F64Floor = 0x9C, F64Trunc = 0x9D,
  F64Nearest = 0x9E, F64Sqrt = 0x9F, F64Add = 0xA0, F64Sub = 0xA1, F64Mul = 0xA2,
  F64Div = 0xA3, F64Min = 0xA4, F64Max = 0xA5, F64Copysign = 0xA6,
  I32WrapI64 = 0xA7, I32TruncF32S = 0xA8, I32TruncF32U = 0xA9, I32TruncF64S = 0xAA,
  I32TruncF64U = 0xAB, I64ExtendI32S = 0xAC, I64ExtendI32U = 0xAD,
  I64TruncF32S = 0xAE, I64TruncF32U = 0xAF, I64TruncF64S = 0xB0, I64TruncF64U = 0xB1,
  F32ConvertI32S = 0xB2, F32ConvertI32U = 0xB3, F32ConvertI64S = 0xB4,
  F32ConvertI64U = 0xB5, F32DemoteF64 = 0xB6, F64ConvertI32S = 0xB7,
  F64ConvertI32U = 0xB8, F64ConvertI64S = 0xB9, F64ConvertI64U = 0xBA,
  F64PromoteF32 = 0xBB, I32ReinterpretF32 = 0xBC, I64ReinterpretF64 = 0xBD,
  F32ReinterpretI32 = 0xBE, F64ReinterpretI64 = 0xBF,
  I32Extend8S = 0xC0, I32Extend16S = 0xC1, I64Extend8S = 0xC2, I64Extend16S = 0xC3,
  I64Extend32S = 0xC4,
  RefNull = 0xD0, RefIsNull = 0xD1, RefFunc = 0xD2,
  MemoryInit = 0xFC08, DataDrop = 0xFC09, MemoryCopy = 0xFC0A, MemoryFill = 0xFC0B,
  TableInit = 0xFC0C, ElemDrop = 0xFC0D, TableCopy = 0xFC0E, TableGrow = 0xFC0F,
  TableSize = 0xFC10, TableFill = 0xFC11,
  I32TruncSatF32S = 0xFC00, I32TruncSatF32U = 0xFC01, I32TruncSatF64S = 0xFC02,
  I32TruncSatF64U = 0xFC03, I64TruncSatF32S = 0xFC04, I64TruncSatF32U = 0xFC05,
  I64TruncSatF64S = 0xFC06, I64TruncSatF64U = 0xFC07,
};

struct FuncType {
  std::vector<ValType> params;
  std::vector<ValType> results;
  bool operator==(const FuncType& o) const {
    return params == o.params && results == o.results;
  }
  bool operator!=(const FuncType& o) const { return !(*this == o); }
};

struct Limits {
  uint64_t min = 0;
  uint64_t max = 0;
  bool has_max = false;
};

struct TableType {
  ValType elem = ValType::FuncRef;
  Limits limits;
};

struct MemoryType {
  Limits limits;
  bool shared = false;
};

struct GlobalType {
  ValType type = ValType::I32;
  bool mut = false;
  bool operator==(const GlobalType& o) const { return type == o.type && mut == o.mut; }
};

struct Import {
  std::string module;
  std::string name;
  uint8_t kind = 0;  // 0 func, 1 table, 2 memory, 3 global, 4 tag
  uint32_t type_index = 0;  // func type index, or tag type index (kind 4)
  TableType table;
  MemoryType memory;
  GlobalType global;
};

struct Export {
  std::string name;
  uint8_t kind = 0;  // 0 func, 1 table, 2 memory, 3 global, 4 tag
  uint32_t index = 0;
};

struct Instr {
  Op op = Op::Nop;
  uint32_t a = 0;
  uint32_t b = 0;
  uint64_t imm = 0;
  uint32_t match = 0;   // matching End for Block/Loop/If/Try
  uint32_t match2 = 0;  // Else for If, or End when there is no Else
  ValType val = ValType::Void;  // block value type / ref type / typed select
  uint32_t type_index = kNoIndex;  // block type index when > 0 params/results
  std::vector<uint32_t> labels;  // br_table targets; b is the default; try catch PCs
};

struct GlobalDef {
  GlobalType type;
  std::vector<Instr> init;
};

struct ElemSegment {
  bool passive = false;
  bool declarative = false;
  uint32_t table_index = 0;
  ValType ref_type = ValType::FuncRef;
  std::vector<Instr> offset;
  std::vector<std::vector<Instr>> init;
};

struct DataSegment {
  bool passive = false;
  uint32_t memory_index = 0;
  std::vector<Instr> offset;
  std::vector<uint8_t> bytes;
};

struct FuncBody {
  std::vector<ValType> locals;
  std::vector<Instr> code;
};

struct Module {
  std::vector<FuncType> types;
  std::vector<Import> imports;
  std::vector<uint32_t> func_types;  // defined function type indices
  std::vector<TableType> tables;
  std::vector<MemoryType> memories;
  std::vector<GlobalDef> globals;
  std::vector<Export> exports;
  bool has_start = false;
  uint32_t start = kNoIndex;
  std::vector<ElemSegment> elems;
  std::vector<FuncBody> codes;
  std::vector<DataSegment> data;
  std::vector<uint32_t> tags;  // defined tag type indices (function types, no results)
  bool has_data_count = false;
  uint32_t data_count = 0;

  uint32_t imported_funcs() const {
    uint32_t n = 0;
    for (const Import& imp : imports) if (imp.kind == 0) ++n;
    return n;
  }
  uint32_t imported_tables() const {
    uint32_t n = 0;
    for (const Import& imp : imports) if (imp.kind == 1) ++n;
    return n;
  }
  uint32_t imported_memories() const {
    uint32_t n = 0;
    for (const Import& imp : imports) if (imp.kind == 2) ++n;
    return n;
  }
  uint32_t imported_globals() const {
    uint32_t n = 0;
    for (const Import& imp : imports) if (imp.kind == 3) ++n;
    return n;
  }
  uint32_t imported_tags() const {
    uint32_t n = 0;
    for (const Import& imp : imports) if (imp.kind == 4) ++n;
    return n;
  }
  uint32_t total_funcs() const { return imported_funcs() + static_cast<uint32_t>(codes.size()); }
  uint32_t total_tags() const { return imported_tags() + static_cast<uint32_t>(tags.size()); }
};

struct Value {
  ValType type = ValType::I32;
  uint64_t bits = 0;
  // For non-null funcref values; kept as a shared handle so references can be
  // stored in tables shared across instances.
  std::shared_ptr<const FunctionRef> ref_handle;

  static Value i32(int32_t v) {
    Value x;
    x.type = ValType::I32;
    x.bits = static_cast<uint32_t>(v);
    return x;
  }
  static Value i64(int64_t v) {
    Value x;
    x.type = ValType::I64;
    x.bits = static_cast<uint64_t>(v);
    return x;
  }
  static Value f32(float v);
  static Value f64(double v);
  static Value ref(ValType t, uint64_t idx) {
    Value x;
    x.type = t;
    x.bits = idx;
    return x;
  }
  static Value null_ref(ValType t) {
    Value x;
    x.type = t;
    x.bits = kNoIndex;
    return x;
  }
  static Value func_ref(std::shared_ptr<const FunctionRef> r) {
    Value x;
    x.type = ValType::FuncRef;
    x.bits = 0;
    x.ref_handle = std::move(r);
    return x;
  }
  bool is_null() const {
    if (type == ValType::FuncRef) return ref_handle == nullptr;
    return bits == kNoIndex;
  }
  int32_t as_i32() const { return static_cast<int32_t>(static_cast<uint32_t>(bits)); }
  int64_t as_i64() const { return static_cast<int64_t>(bits); }
  float as_f32() const;
  double as_f64() const;
};

// Host-visible runtime objects. Memories and tables can be shared between the
// host and any number of instances by passing the same shared_ptr in an
// ImportObject.
struct Memory {
  MemoryType type;
  std::vector<uint8_t> bytes;
};

struct Table {
  TableType type;
  std::vector<Value> elems;  // ref-typed values; null entries via Value::null_ref
};

struct Global {
  GlobalType type;
  Value value;
};

struct Tag {
  FuncType type;
};

struct HostFunction {
  using Callback = std::function<bool(Instance&, const std::vector<Value>&,
                                      std::vector<Value>&, std::string&)>;
  Callback call;
};

struct HostImport {
  enum class Kind : uint8_t { Function = 0, Table = 1, Memory = 2, Global = 3, Tag = 4 };
  std::string module;
  std::string name;
  Kind kind = Kind::Function;
  FuncType func_type;
  HostFunction function;
  std::shared_ptr<Table> table;
  std::shared_ptr<Memory> memory;
  std::shared_ptr<Global> global;
  std::shared_ptr<Tag> tag;
};

// Explicit, capability-limited host interface. Nothing is resolvable unless it
// is added here: there are no ambient imports (no WASI, filesystem or network).
struct ImportObject {
  std::vector<HostImport> imports;

  void add_function(std::string module, std::string name, FuncType type,
                    HostFunction::Callback call);
  void add_table(std::string module, std::string name, std::shared_ptr<Table> table);
  void add_memory(std::string module, std::string name, std::shared_ptr<Memory> memory);
  void add_global(std::string module, std::string name, std::shared_ptr<Global> global);
  void add_tag(std::string module, std::string name, std::shared_ptr<Tag> tag);
};

std::shared_ptr<Memory> make_memory(uint32_t min_pages, int64_t max_pages = -1,
                                    bool shared = false, std::string* err = nullptr);
std::shared_ptr<Table> make_table(ValType elem, uint32_t min, int64_t max = -1,
                                  std::string* err = nullptr);
std::shared_ptr<Global> make_global(ValType type, bool mut, Value value);
std::shared_ptr<Tag> make_tag(FuncType type);

struct RuntimeConfig {
  uint64_t fuel = 50'000'000;
  uint64_t max_memory_bytes = 512ull * 1024ull * 1024ull;
  uint32_t max_call_depth = 256;  // conservative for deeply recursive interpreters
  uint32_t max_table_elems = 1'000'000;
  uint64_t time_limit_ms = 5'000;  // 0 disables the wall-clock limit
};

struct Instance {
  std::shared_ptr<const Module> module;
  std::vector<std::shared_ptr<Global>> globals;
  std::vector<std::shared_ptr<Memory>> memories;
  std::vector<std::shared_ptr<Table>> tables;
  std::vector<std::shared_ptr<Tag>> tags;
  std::vector<std::shared_ptr<const FunctionRef>> function_refs;  // imports + defined
  std::vector<bool> elem_dropped;
  std::vector<bool> data_dropped;
  RuntimeConfig config;
  uint64_t fuel = 0;
  uint64_t deadline_ms = 0;  // absolute steady_clock ms, 0 = no deadline
};

bool decode(std::string_view bytes, Module& out, std::string& err);
bool validate(const Module& mod, std::string& err);
bool decode_and_validate(std::string_view bytes, Module& out, std::string& err);
bool instantiate(std::shared_ptr<const Module> mod, Instance& out, std::string& err,
                 const RuntimeConfig& config = {});
bool instantiate(std::shared_ptr<const Module> mod, Instance& out, std::string& err,
                 const ImportObject& imports, const RuntimeConfig& config = {});
bool invoke(Instance& inst, uint32_t func_index, const std::vector<Value>& args,
            std::vector<Value>& results, std::string& err);
bool invoke_export(Instance& inst, std::string_view name, const std::vector<Value>& args,
                   std::vector<Value>& results, std::string& err);
const Export* find_export(const Module& mod, std::string_view name);

}  // namespace btui::wasm
