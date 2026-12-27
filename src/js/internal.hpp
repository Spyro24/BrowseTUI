#pragma once

// Internal runtime structures shared by the interpreter and built-ins.
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "js/ast.hpp"
#include "js/js.hpp"

namespace btui::js {

struct Object;

struct PropertyKey {
  std::u16string name;
  std::shared_ptr<SymbolData> sym;

  PropertyKey() = default;
  explicit PropertyKey(std::u16string n) : name(std::move(n)) {}
  static PropertyKey from_symbol(std::shared_ptr<SymbolData> s) {
    PropertyKey k;
    k.sym = std::move(s);
    return k;
  }
  bool is_symbol() const { return sym != nullptr; }
  bool operator==(const PropertyKey& o) const {
    if (is_symbol() || o.is_symbol()) return sym == o.sym;
    return name == o.name;
  }
};

struct PropertyKeyHash {
  size_t operator()(const PropertyKey& k) const {
    if (k.is_symbol()) {
      return std::hash<const void*>()(k.sym.get()) * 0x9E3779B97F4A7C15ull;
    }
    return std::hash<std::u16string>()(k.name);
  }
};

struct Property {
  Value value;
  Value getter;
  Value setter;
  bool accessor = false;
  bool writable = true;
  bool enumerable = true;
  bool configurable = true;
};

enum class ObjectKind : uint8_t {
  Ordinary,
  Array,
  Function,
  NativeFunction,
  Error,
  Map,
  Set,
  WeakMap,
  WeakSet,
  RegExp,
  Promise,
  Iterator,
};

struct ThrowException {
  Value value;
};

struct SandboxAbort {
  std::string message;
};

struct Environment;
struct PromiseReaction;

struct FieldSpec {
  Value key;
  const ast::Node* init = nullptr;
};

struct FunctionData {
  std::shared_ptr<ast::Program> program;
  const ast::Node* node = nullptr;
  std::shared_ptr<Environment> env;
  bool strict = false;
  bool is_arrow = false;
  std::shared_ptr<Object> home_object;       // for super.prop
  std::shared_ptr<Object> super_constructor; // for super()
  bool derived_constructor = false;
  bool is_class_constructor = false;
  bool is_generator = false;
  bool is_async = false;
  const ast::Node* body = nullptr;
  bool expression_body = false;
  std::u16string source_name;
  std::vector<FieldSpec> instance_fields;
};

using NativeFn = std::function<Value(Runtime::Impl&, const Value& this_arg,
                                     const std::vector<Value>& args, bool construct)>;

struct Object {
  ObjectKind kind = ObjectKind::Ordinary;
  std::shared_ptr<Object> prototype;
  std::vector<PropertyKey> order;
  std::unordered_map<PropertyKey, Property, PropertyKeyHash> props;

  // Array elements (ValueType::Empty marks a hole).
  std::vector<Value> elements;

  // Functions.
  bool callable = false;
  bool is_constructor = false;
  NativeFn native;
  std::shared_ptr<FunctionData> func;

  // Bound functions.
  std::shared_ptr<Object> bound_target;
  Value bound_this;
  std::vector<Value> bound_args;

  // Primitive wrappers / regexp / error internals.
  Value primitive;

  // Map / Set entries (insertion order); Set stores key in first, value empty.
  std::vector<std::pair<Value, Value>> map_entries;

  // RegExp.
  std::u16string regex_pattern;
  std::u16string regex_flags;
  std::vector<std::pair<int, std::u16string>> regex_group_names;

  // Iterator state.
  std::shared_ptr<Object> iter_target;
  std::vector<Value> iter_items;
  size_t iter_index = 0;
  bool iter_done = false;
  int iter_kind = 0;  // 0 values, 1 keys, 2 entries

  // Promise state (basic implementation).
  int promise_state = 0;  // 0 pending, 1 fulfilled, 2 rejected
  Value promise_value;
  bool promise_handled = false;
  std::vector<std::shared_ptr<PromiseReaction>> reactions;

  bool extensible = true;
  bool frozen = false;
  bool sealed = false;
};

struct PromiseReaction {
  Value on_fulfilled;
  Value on_rejected;
  std::function<void(const Value&)> resolve_result;
  std::function<void(const Value&)> reject_result;
};

struct Binding {
  Value value;
  bool mutable_binding = true;
  bool initialized = true;
};

struct Environment : std::enable_shared_from_this<Environment> {
  std::shared_ptr<Environment> parent;
  std::unordered_map<std::u16string, Binding> vars;
  bool function_scope = false;
  bool strict = false;
  bool has_this = false;
  Value this_value;
  Value new_target;
  std::shared_ptr<Object> home_object;
  std::shared_ptr<Object> super_constructor;
  std::shared_ptr<Object> function_object;
  bool derived = false;
};

struct Runtime::Impl {
  Config config;
  Stats stats;
  uint64_t deadline_ms = 0;
  uint32_t depth = 0;
  uint64_t last_regex_steps = 0;
  bool in_eval = false;
  bool had_error = false;
  std::string last_error;
  std::shared_ptr<ast::Program> active_program;

  std::shared_ptr<Object> global;
  std::shared_ptr<Environment> global_env;
  // Weak registry used only for cycle-breaking at teardown (no JS GC yet).
  std::vector<std::weak_ptr<Object>> tracked_objects;
  std::vector<std::weak_ptr<Environment>> tracked_envs;
  size_t tracked_prune_at = 4096;
  std::vector<ConsoleEntry> console;
  std::function<void(const ConsoleEntry&)> console_cb;
  std::mt19937_64 rng;
  std::vector<std::function<void()>> microtasks;

  std::unordered_map<std::u16string, std::shared_ptr<SymbolData>> symbol_registry;

  // Intrinsics.
  std::shared_ptr<Object> object_proto, function_proto, array_proto, string_proto,
      number_proto, boolean_proto, symbol_proto, error_proto, type_error_proto,
      range_error_proto, reference_error_proto, syntax_error_proto, uri_error_proto,
      eval_error_proto, map_proto, set_proto, weakmap_proto, weakset_proto,
      regexp_proto, promise_proto, iterator_proto, array_iter_proto, string_iter_proto,
      map_iter_proto, set_iter_proto, console_obj, math_obj, json_obj, reflect_obj,
      date_proto, arraybuffer_proto, typedarray_proto, dataview_proto;
  std::shared_ptr<Object> eval_fn;
  std::shared_ptr<Object> array_iterator_fn, string_iterator_fn, map_entries_fn,
      map_keys_fn, map_values_fn, set_values_fn, set_entries_fn;

  std::shared_ptr<SymbolData> sym_iterator, sym_async_iterator, sym_to_string_tag,
      sym_has_instance, sym_to_primitive, sym_is_concat_spreadable, sym_species,
      sym_match, sym_match_all, sym_replace, sym_search, sym_split, sym_unscopables;

  Impl();
  ~Impl();

  // Sandbox accounting.
  void setup();
  void tick(uint64_t n = 1);
  void check_deadline();
  void account_alloc(uint64_t bytes);
  [[noreturn]] void throw_value(Value v);
  [[noreturn]] void throw_error(const char* type, const std::string& msg);
  [[noreturn]] void abort_sandbox(const std::string& msg);
  Value make_error(const char* type, const std::string& msg);

  // Allocation helpers.
  std::shared_ptr<Object> new_object(ObjectKind kind = ObjectKind::Ordinary,
                                     std::shared_ptr<Object> proto = nullptr);
  Value make_string(std::u16string s);
  Value make_string_utf8(std::string_view s);
  std::shared_ptr<Object> new_array(std::vector<Value> elems = {});
  std::shared_ptr<Object> new_native(const std::string& name, uint32_t arity, NativeFn fn,
                                     bool constructor = false);
  std::shared_ptr<Object> new_function(std::shared_ptr<FunctionData> data,
                                       const std::u16string& name, uint32_t length,
                                       bool constructor);
  std::shared_ptr<SymbolData> make_symbol(const std::u16string& description, bool has_desc);

  // Conversions and equality.
  bool to_boolean(const Value& v);
  double to_number(const Value& v);
  std::u16string to_string(const Value& v);
  Value to_primitive(const Value& v, int hint);  // 0 default, 1 number, 2 string
  std::shared_ptr<Object> to_object(const Value& v);
  PropertyKey to_property_key(const Value& v);
  std::u16string number_to_string(double d);
  double string_to_number(const std::u16string& s);
  std::u16string number_to_string_radix(double d, int radix);
  bool strict_equal(const Value& a, const Value& b);
  bool abstract_equal(const Value& a, const Value& b);
  bool same_value(const Value& a, const Value& b);
  bool same_value_zero(const Value& a, const Value& b);

  // Properties.
  bool get_own_property(const std::shared_ptr<Object>& o, const PropertyKey& key,
                        Property& out);
  void define_property(const std::shared_ptr<Object>& o, const PropertyKey& key,
                       Property prop);
  void define_data(const std::shared_ptr<Object>& o, const PropertyKey& key, Value value,
                   bool writable = true, bool enumerable = true, bool configurable = true);
  Value get_property(const Value& base, const PropertyKey& key);
  void set_property(const Value& base, const PropertyKey& key, const Value& value,
                    bool strict);
  bool has_property(const Value& base, const PropertyKey& key);
  bool delete_property(const Value& base, const PropertyKey& key, bool strict);
  std::vector<PropertyKey> own_enumerable_keys(const std::shared_ptr<Object>& o);
  std::vector<PropertyKey> own_keys(const std::shared_ptr<Object>& o);

  // Calls and functions.
  bool is_callable(const Value& v) const;
  bool is_constructor(const Value& v) const;
  Value call(const Value& fn, const Value& this_arg, const std::vector<Value>& args);
  Value construct(const Value& fn, const std::vector<Value>& args);
  Value call_object(const std::shared_ptr<Object>& fn, const Value& this_arg,
                    const std::vector<Value>& args, bool construct,
                    const Value& new_target, const std::shared_ptr<Object>& derived_home);
  Value call_function_data(const std::shared_ptr<Object>& fn, const std::shared_ptr<FunctionData>& data,
                           const Value& this_arg, const std::vector<Value>& args, bool construct,
                           const Value& new_target);

  // Iteration.
  Value get_iterator(const Value& iterable);
  bool iterator_next(const Value& iterator, Value& value, bool& done);
  std::vector<Value> collect_iterable(const Value& iterable);

  // Evaluation.
  Value eval_program(const std::shared_ptr<ast::Program>& program);
  Value eval_node(ast::Node& node, std::shared_ptr<Environment> env);

  struct Completion {
    enum class Type { Normal, Return, Break, Continue };
    Type type = Type::Normal;
    Value value;
    std::u16string label;
  };
  void eval_expression_statement(ast::Node& node, std::shared_ptr<Environment> env);
  Value eval_expression(ast::Node& node, std::shared_ptr<Environment> env);
  Completion eval_statement(ast::Node& node, std::shared_ptr<Environment> env);
  Completion eval_loop(ast::Node& node, std::shared_ptr<Environment> env, const std::u16string& label);
  Completion eval_block_statements(ast::Node& block, std::shared_ptr<Environment> env);
  Completion eval_block(ast::Node& block, std::shared_ptr<Environment> env, bool scoped);
  void hoist_declarations(ast::Node& block, const std::shared_ptr<Environment>& env,
                          bool is_function_body);
  void hoist_block_lexical(ast::Node& block, const std::shared_ptr<Environment>& env);
  void bind_function_decl(ast::Node& node, const std::shared_ptr<Environment>& env);
  Value create_function(ast::Node& node, const std::shared_ptr<Environment>& env,
                        const std::shared_ptr<Object>& home = nullptr,
                        const std::shared_ptr<Object>& super_ctor = nullptr,
                        bool derived = false);
  Value eval_class(ast::Node& node, std::shared_ptr<Environment> env);
  void bind_pattern(ast::Node& pattern, const Value& value, const std::shared_ptr<Environment>& env,
                    const std::string& decl_kind, bool strict);
  void assign_target(ast::Node& target, const Value& value, const std::shared_ptr<Environment>& env,
                     bool strict);
  ast::NodePtr convert_to_pattern(ast::NodePtr expr, std::string& err);
  Value resolve_identifier(const std::u16string& name, const std::shared_ptr<Environment>& env);
  void assign_identifier(const std::u16string& name, const Value& value,
                         const std::shared_ptr<Environment>& env, bool strict);
  void declare_binding(const std::shared_ptr<Environment>& env, const std::u16string& name,
                       const std::string& kind, bool initialized, const Value& value);
  std::shared_ptr<Environment> make_block_env(const std::shared_ptr<Environment>& parent);
  Value eval_call(ast::Node& node, std::shared_ptr<Environment> env);
  std::shared_ptr<Environment> var_env(std::shared_ptr<Environment> env);
  Value eval_chain(ast::Node& node, std::shared_ptr<Environment> env);
  bool current_strict(const std::shared_ptr<Environment>& env) const;
  Value current_this(const std::shared_ptr<Environment>& env);
  void init_instance_fields(const std::shared_ptr<Object>& fn, const std::shared_ptr<Object>& obj,
                            const std::shared_ptr<Environment>& env);
  void set_this_in_env(const std::shared_ptr<Environment>& env, const Value& v);
};

// Built-ins (builtins.cpp).
void install_builtins(Runtime::Impl& rt);
Value json_parse(Runtime::Impl& rt, const std::u16string& text);
std::u16string json_stringify(Runtime::Impl& rt, const Value& v, const Value& replacer,
                              const Value& space, bool& ok);
Value regexp_create(Runtime::Impl& rt, const std::u16string& pattern,
                    const std::u16string& flags);
bool regexp_exec(Runtime::Impl& rt, const std::shared_ptr<Object>& re,
                 const std::u16string& input, std::vector<std::u16string>& captures,
                 size_t& match_start, size_t& match_end, int& index,
                 std::vector<bool>* capture_matched = nullptr,
                 std::vector<int64_t>* capture_starts = nullptr,
                 std::vector<int64_t>* capture_ends = nullptr);
bool regexp_test(Runtime::Impl& rt, const std::shared_ptr<Object>& re,
                 const std::u16string& input);
std::u16string regexp_replace_all(Runtime::Impl& rt, const std::shared_ptr<Object>& re,
                                  const std::u16string& input,
                                  const std::function<std::u16string(const std::u16string&, size_t,
                                                                     const std::vector<std::u16string>&,
                                                                     size_t)>& repl,
                                  bool& ok);

}  // namespace btui::js
