#pragma once

// Public API for btui's own JavaScript engine (standalone, no host access
// unless explicitly granted through the Runtime bindings).
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace btui::js {

namespace ast { struct Program; }
struct Object;
struct Environment;
struct SymbolData;

enum class ValueType : uint8_t {
  Undefined,
  Null,
  Boolean,
  Number,
  String,
  Symbol,
  Object,
  Empty,  // internal sentinel: array holes, optional-chain short circuit
};

class Value {
 public:
  Value() = default;
  static Value undefined();
  static Value null();
  static Value boolean(bool v);
  static Value number(double v);
  static Value string(std::u16string s);
  static Value string_utf8(std::string_view s);
  static Value symbol(std::shared_ptr<SymbolData> s);
  static Value object(std::shared_ptr<Object> o);
  static Value empty();

  ValueType type() const { return type_; }
  bool is_undefined() const { return type_ == ValueType::Undefined; }
  bool is_null() const { return type_ == ValueType::Null; }
  bool is_nullish() const { return type_ == ValueType::Undefined || type_ == ValueType::Null; }
  bool is_boolean() const { return type_ == ValueType::Boolean; }
  bool is_number() const { return type_ == ValueType::Number; }
  bool is_string() const { return type_ == ValueType::String; }
  bool is_symbol() const { return type_ == ValueType::Symbol; }
  bool is_object() const { return type_ == ValueType::Object; }
  bool is_empty() const { return type_ == ValueType::Empty; }

  bool boolean() const { return bool_; }
  double number() const { return num_; }
  const std::u16string& str() const;
  const std::shared_ptr<SymbolData>& symbol() const { return sym_; }
  const std::shared_ptr<Object>& obj() const { return obj_; }
  std::string to_utf8() const;

 private:
  ValueType type_ = ValueType::Undefined;
  bool bool_ = false;
  double num_ = 0.0;
  std::shared_ptr<const std::u16string> str_;
  std::shared_ptr<SymbolData> sym_;
  std::shared_ptr<Object> obj_;
};

struct SymbolData {
  bool has_description = false;
  std::u16string description;
  bool is_registered = false;
};

// UTF-8 <-> UTF-16 helpers (lone surrogates map to U+FFFD on UTF-8 output).
std::u16string utf8_to_u16(std::string_view s);
std::string u16_to_utf8(std::u16string_view s);

// Sandbox / execution limits. A zero limit disables that limit.
struct Config {
  uint64_t step_limit = 10'000'000;      // bytecode/statement/loop budget per eval
  uint64_t time_limit_ms = 5'000;        // wall-clock budget per eval
  uint32_t max_call_depth = 256;         // JS + host call nesting cap
  uint64_t max_heap_bytes = 64ull * 1024ull * 1024ull;  // accounted objects/strings
  size_t max_string_length = 1u << 20;   // UTF-16 code units
  uint64_t regex_step_limit = 1'000'000;
  bool allow_eval = false;               // eval()/Function constructor
  uint64_t random_seed = 0x9E3779B97F4A7C15ull;
};

enum class ConsoleLevel { Log, Warn, Error };

struct ConsoleEntry {
  ConsoleLevel level = ConsoleLevel::Log;
  std::string text;
};

// Host-provided native function: receives JS arguments and returns a value.
// Returning false fills err and raises a JS Error with that message.
struct HostFunction {
  using Callback = std::function<bool(const std::vector<Value>& args, Value& result,
                                      std::string& err)>;
  std::string name;
  uint32_t arity = 0;
  Callback call;
};

// Host-provided native method that also receives the JS `this` value.
struct HostMethod {
  using Callback = std::function<bool(const Value& this_arg,
                                      const std::vector<Value>& args, Value& result,
                                      std::string& err)>;
};

struct Stats {
  uint64_t steps = 0;
  uint64_t objects_allocated = 0;
  uint64_t heap_bytes = 0;
  uint64_t calls = 0;
};

class Runtime {
 public:
  explicit Runtime(Config config = {});
  ~Runtime();
  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  // Explicit, capability-limited host interface: nothing is reachable from
  // script unless bound here (besides the built-in ECMAScript intrinsics).
  bool define_global_function(const std::string& name, uint32_t arity,
                              HostFunction::Callback call, std::string* err = nullptr);
  // Like define_global_function, but the callback also receives the JS this.
  bool define_global_method(const std::string& name, uint32_t arity,
                            HostMethod::Callback call, std::string* err = nullptr);
  bool define_global_value(const std::string& name, Value value, std::string* err = nullptr);

  // Native host bindings. All values must belong to this Runtime.
  Value make_object();
  Value make_array(std::vector<Value> elements = {});
  // Returns a callable (non-constructor) native function object.
  Value make_function(const std::string& name, uint32_t arity, HostMethod::Callback call);
  // Builds an Error object of the given type (e.g. "TypeError").
  Value make_error(const std::string& type, const std::string& message);

  bool get_property(const Value& object, const std::string& name, Value& out) const;
  bool set_property(const Value& object, const std::string& name, Value value);
  bool has_property(const Value& object, const std::string& name) const;
  bool delete_property(const Value& object, const std::string& name);
  bool define_property(const Value& object, const std::string& name, Value value,
                       bool writable = true, bool enumerable = true,
                       bool configurable = true);
  // Defines an accessor property; getter/setter may be undefined().
  bool define_accessor(const Value& object, const std::string& name, Value getter,
                       Value setter, bool enumerable = true, bool configurable = true);
  // Array element helpers (index access on any object with indexed storage).
  bool get_element(const Value& object, uint32_t index, Value& out) const;
  bool set_element(const Value& object, uint32_t index, Value value);
  bool define_element(const Value& object, uint32_t index, Value value);
  bool is_callable_value(const Value& value) const;

  // String/number/boolean conversions using the runtime's JS semantics.
  bool to_string(const Value& value, std::string& out, std::string& err);
  bool to_number(const Value& value, double& out, std::string& err);
  bool to_boolean(const Value& value, bool& out) const;

  // Calls a JS function value with the given this/arguments, catching JS
  // exceptions and sandbox aborts into err, then drains the microtask queue.
  bool invoke(const Value& fn, const Value& this_arg, const std::vector<Value>& args,
              Value& result, std::string& err);
  // Drains queued promise microtasks; catches exceptions into err.
  bool drain_microtasks(std::string& err);

  // Evaluates a script in the global scope. On syntax errors, uncaught
  // exceptions or sandbox violations returns false and fills err.
  bool eval(std::string_view source, const std::string& filename, Value& result,
            std::string& err);
  bool eval(std::string_view source, Value& result, std::string& err);
  // Runs an already parsed Program (which must stay alive and unchanged).
  bool eval_parsed(const std::shared_ptr<ast::Program>& program, Value& result,
                   std::string& err);

  // Built-in console output sink.
  void set_console_callback(std::function<void(const ConsoleEntry&)> cb);
  const std::vector<ConsoleEntry>& console_output() const;
  void clear_console_output();

  Value global_object() const;
  const Config& config() const;
  void set_config(const Config& config);
  Stats stats() const;
  uint64_t regex_steps_last() const;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace btui::js
