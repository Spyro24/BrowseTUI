#pragma once

// AST for the btui JavaScript engine. Nodes are arena-less unique_ptrs owned
// by a Program; functions keep the Program alive via shared_ptr.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace btui::js::ast {

enum class NodeKind {
  Program, Block, Empty, ExprStmt, VarDecl, VarDeclarator, FunctionDecl, ClassDecl,
  If, While, DoWhile, For, ForIn, ForOf, Switch, Case, Break, Continue, Return,
  Throw, Try, Labeled,
  Number, String, Boolean, Null, Identifier, This, Super, NewTarget,
  ArrayLit, ObjectLit, Property, Spread, FunctionExpr, Arrow,
  Unary, Update, Binary, Logical, Assign, Conditional, Sequence,
  Member, Call, New, Template, TaggedTemplate, RegExpLit,
  ClassMember, ClassExpr, ArrayPattern, ObjectPattern, AssignPattern, RestPattern,
  Yield, Await, OptionalChain,
};

struct Node;
using NodePtr = std::unique_ptr<Node>;

// Field usage by kind (see parser.cpp):
//  Program: left = Block
//  Block: list = statements
//  ExprStmt: left = expr
//  VarDecl: text = var/let/const, list = VarDeclarator(left=pattern, right=init?)
//  FunctionDecl: text = name, params/defaults/rest_param, left = body Block
//  ClassDecl/ClassExpr: text = name?, left = superclass?, list = ClassMember
//  ClassMember: text = method/get/set/constructor/field, left=key (or computed
//    expr when computed), right=body Block (methods) or init expr (fields),
//    params/defaults/rest_param for methods, flags is_static/async/generator
//  If: left=test, right=then, third=else?
//  While: left=test, right=body
//  DoWhile: left=body, right=test
//  For: left=init?, right=test?, third=update?, list[0]=body
//  ForIn/ForOf: left=target (VarDecl or pattern/expr), right=iterable,
//    list[0]=body, flag=await
//  Switch: left=discriminant, list=Case(left=test?, list=stmts)
//  Break/Continue: text=label?
//  Return/Throw: left=arg?
//  Try: left=try Block, right=catch Block?, third=finally Block?,
//    params[0]=catch pattern?
//  Labeled: text=label, left=statement
//  Identifier: text=name
//  Number: number; String: text; Boolean: boolean_value; Null
//  RegExpLit: text=pattern, text2=flags
//  ArrayLit: list=elements (nullptr=hole, Spread)
//  ObjectLit: list=Property; Property text=init/get/set/method/spread,
//    computed flag, left=key (or spread arg), right=value (or method body Block)
//  FunctionExpr/Arrow: text=name?, params/defaults/rest_param, left=body,
//    flag2 = arrow expression body (left is expr instead of Block)
//  Unary: text=op, left; Update: text=op, flag=prefix, left
//  Binary/Logical: text=op, left, right
//  Assign: text=op, left=target, right=value
//  Conditional: left=test, right=consequent, third=alternate
//  Sequence: list
//  Member: left=object, if computed right=key expr else text=property name,
//    computed, flag=optional-chain link, flag2=optional access
//  Call: left=callee, list=args, flag=in optional chain, flag2=optional call
//  New: left=callee, list=args
//  Template: parts=cooked strings, list=expressions
//  TaggedTemplate: left=tag, right=Template
//  Yield: left=arg?, flag=delegate (yield*)
//  Await: left=arg
//  ArrayPattern: list=elements (null=elision), RestPattern allowed
//  ObjectPattern: list=Property(init: left=key, right=pattern; rest: right=pattern)
//  AssignPattern: left=pattern, right=default; RestPattern: left=pattern
struct Node {
  NodeKind kind = NodeKind::Empty;
  int line = 0;
  double number = 0.0;
  bool boolean_value = false;
  bool flag = false;
  bool flag2 = false;
  bool computed = false;
  bool is_static = false;
  bool is_async = false;
  bool is_generator = false;
  bool strict_mode = false;
  std::u16string text;
  std::u16string text2;
  std::vector<NodePtr> list;
  NodePtr left, right, third;
  std::vector<NodePtr> params;
  std::vector<NodePtr> defaults;
  NodePtr rest_param;
  std::vector<std::u16string> parts;
  std::vector<std::u16string> raw_parts;
};

struct Program {
  NodePtr body;
  std::u16string source;
  std::u16string filename;
  bool strict = false;
  bool has_use_strict = false;
};

// Parses UTF-16 source into a Program. Returns false and fills err on syntax
// errors (err is UTF-8).
bool parse_program(const std::u16string& source, const std::u16string& filename,
                   std::shared_ptr<Program>& out, std::string& err);

}  // namespace btui::js::ast
