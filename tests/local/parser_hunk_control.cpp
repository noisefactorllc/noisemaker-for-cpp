// Local-only RED control for the binding() hunk in src/dsl/parser.cpp.
//
// Links the real parser, lexer and error translation units only: no catalog,
// no registry, no renderer, no replica. It is deliberately a *control*, not a
// regression test: the RED checks encode behaviour the hunk owes (a `.`
// continuation after a non-read starter stays inside the binding) and so fail
// on 2514a9d. The GREEN checks pin what the hunk already gets right so a fix
// cannot buy the red by breaking them.
//
// Build (existing C++ flags plus -O0, minimum target, one job). One line, no
// continuations, because a trailing backslash inside a // comment is -Wcomment:
//   g++ -std=c++20 -O0 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -Iinclude tests/local/parser_hunk_control.cpp src/dsl/parser.cpp src/dsl/lexer.cpp src/dsl/error.cpp -o build/ctl/parser_hunk_control
#include "noisemaker/dsl/parser.hpp"

#include <iostream>
#include <string>
#include <variant>

using namespace noisemaker::dsl;

namespace {

int failures = 0;
int reds = 0;

void report(bool ok, const char* label, const std::string& extra) {
  std::cout << (ok ? "PASS " : "FAIL ") << label << " | " << extra << "\n";
  if (!ok) ++failures;
}

std::string span_of(const DslError& e) {
  return "threw " + std::to_string(e.line) + ":" + std::to_string(e.column) +
         " idx=" + std::to_string(e.index) + " byte=" + std::to_string(e.byte_index) +
         " detail=\"" + e.detail() + "\"";
}

// GREEN: parses and has exactly the stated shape.
void expect_shape(const char* label, const std::string& src, std::size_t bindings,
                  std::size_t chains, std::size_t first_calls) {
  try {
    const Program p = parse(src, "ctl.dsl");
    const std::size_t got = p.chains.empty() ? 0 : p.chains.front().calls.size();
    report(p.bindings.size() == bindings && p.chains.size() == chains && got == first_calls, label,
           "bindings=" + std::to_string(p.bindings.size()) + " chains=" +
               std::to_string(p.chains.size()) + " first_calls=" + std::to_string(got));
  } catch (const DslError& e) {
    report(false, label, span_of(e));
  }
}

// GREEN: exact source span plus detail.
void expect_error(const char* label, const std::string& src, std::size_t line,
                  std::size_t column, const std::string& detail) {
  try {
    static_cast<void>(parse(src, "ctl.dsl"));
    report(false, label, "accepted; expected an error");
  } catch (const DslError& e) {
    const bool ok = e.line == line && e.column == column && e.detail() == detail;
    report(ok, label, "want " + std::to_string(line) + ":" + std::to_string(column) + " \"" +
                          detail + "\" got " + span_of(e));
  }
}

// GREEN: throws with the stated detail, at any span. Used where the offset is
// owned by whichever branch forwards the call, so pinning it would pin the bug:
// see the mutant note in main().
void expect_error_detail(const char* label, const std::string& src, const std::string& detail) {
  try {
    static_cast<void>(parse(src, "ctl.dsl"));
    report(false, label, "accepted; expected an error");
  } catch (const DslError& e) {
    report(e.detail() == detail, label,
           "want \"" + detail + "\" got " + span_of(e));
  }
}

// RED: a let whose starter is followed by `.<call>` must hold a Chain of
// `calls` elements. This is the assertion the hunk fails today.
void expect_chain_binding(const char* label, const std::string& src, const std::string& name,
                          std::size_t calls, bool red) {
  if (red) ++reds;
  try {
    const Program p = parse(src, "ctl.dsl");
    const Binding* found = nullptr;
    for (const auto& b : p.bindings) {
      if (b.name == name) found = &b;
    }
    if (found == nullptr) {
      report(false, label, "no binding named " + name);
      return;
    }
    if (!std::holds_alternative<Value>(found->value)) {
      report(false, label, "binding " + name + " holds a bare Call, continuation dropped");
      return;
    }
    const Value& v = std::get<Value>(found->value);
    const bool is_chain = v.kind == Value::Kind::chain;
    const std::size_t got = is_chain ? v.chain().calls.size() : 0;
    report(is_chain && got == calls, label,
           "binding " + name + " kind=" + std::string(is_chain ? "chain" : "non-chain") +
               " calls=" + std::to_string(got) + " want calls=" + std::to_string(calls));
  } catch (const DslError& e) {
    // The hunk's signature failure: the leading '.' is re-parsed as a new
    // top-level chain and dies at the dot.
    report(false, label, "continuation left the binding; " + span_of(e));
  }
}

}  // namespace

int main() {
  // The saved-chain scenario from the card, with `let c = 3` in force.
  const std::string head = "search synth, mixer\nseed 7\nlet c = 3\n";

  // GREEN: the baseline statement chain is unaffected by the earlier let.
  expect_shape("green_saved_chain_baseline", head + "noise().write(o0)\nrender(o0)\n", 1, 1, 2);

  // GREEN: the used c() counterpart still binds and is callable.
  expect_shape("green_used_c_counterpart", head + "let d = noise()\nd().write(o0)\nrender(o0)\n", 2,
               1, 2);

  // GREEN: a read starter already flows through expression_chain, so a stored
  // read-chain is a Chain. This is the shape an effect starter owes.
  expect_chain_binding("green_read_starter_chain", "search synth\nlet c = read(o0).invert()\n", "c",
                       2, false);

  // Isolation pair: identical tokens, statement vs binding position.
  // GREEN: `.blendMode(...)` is a valid continuation as a statement.
  expect_shape("green_continuation_as_statement",
               "search synth, mixer\nnoise().blendMode(mode: 1).write(o0)\nrender(o0)\n", 0, 1, 3);

  // RED 1: the same continuation inside a let must stay in the binding.
  expect_chain_binding("red_valid_continuation_in_let",
                       head + "let e = noise().blendMode(mode: 1)\nnoise().write(o0)\nrender(o0)\n",
                       "e", 2, true);

  // RED 2: the card's exact form. The parser validates no effect names
  // (no catalog/registry reference in parser.cpp or lexer.cpp), so `.c()` is as
  // grammatical as `.blendMode()`; the throw is positional, not a bad name.
  expect_chain_binding("red_card_form_c_continuation",
                       head + "let c = noise().c()\nnoise().write(o0)\nrender(o0)\n", "c", 2, true);

  // write / write3d tails stay green and defer their arguments.
  expect_shape("green_write_tail", head + "noise().write(o0)\nrender(o0)\n", 1, 1, 2);
  expect_shape("green_write3d_tail", "search synth3d\nnoise3d().write3d(vol0, geo0)\n", 0, 1, 2);

  // I/O cannot live in a value chain: the parser owns that refusal. The span is
  // deliberately not pinned: on 2514a9d the error comes from the re-parsed
  // top-level chain at the dot (2:16), and a forwarding fix reports the same
  // detail at the call it forwards (2:17). Either way the detail is the claim.
  expect_error_detail("green_write_rejected_in_let", "search synth\nlet c = noise().write(o0)\n",
                      "Expected effect or IO function name");

  const Program w = parse("search synth\nnoise().write(o0)\nrender(o0)\n", "ctl.dsl");
  const auto& write = std::get<Call>(w.chains[0].calls[1]);
  report(write.name == "write" && write.arguments.size() == 1 &&
             write.arguments[0].value.kind == Value::Kind::surface &&
             write.arguments[0].value.surface_value().index == 0,
         "green_write_surface_deferred", "surface=" + write.arguments[0].value.surface_value().name);

  const Program v = parse("search synth3d\nnoise3d().write3d(vol0, geo0)\n", "ctl.dsl");
  const auto& w3 = std::get<Call>(v.chains[0].calls[1]);
  const bool ids = w3.name == "write3d" && w3.arguments.size() == 2 &&
                   w3.arguments[0].value.kind == Value::Kind::identifier &&
                   w3.arguments[1].value.kind == Value::Kind::identifier &&
                   w3.arguments[0].value.identifier_value().name == "vol0" &&
                   w3.arguments[1].value.identifier_value().name == "geo0";
  report(ids, "green_write3d_refs_deferred", "args=" + std::to_string(w3.arguments.size()));

  // Malformed tails in statement position: unambiguous syntax errors.
  expect_error("green_tail_missing_paren", "search synth\nnoise().write(o0\n", 3, 1,
               "Expected \")\"");
  expect_error("green_tail_missing_arg", "search synth\nnoise().blendMode(\n", 3, 1,
               "Expected DSL value");
  expect_error("green_tail_stray_paren", "search synth\nnoise()).write(o0)\n", 2, 8,
               "Expected effect or IO function name");
  // A dangling dot in a let is a syntax error, not a forwarded continuation: on
  // 2514a9d it reports at the dot (2:16) and a fix keeps the same detail but
  // reaches end of input (3:1). Pin the detail only, as above.
  expect_error_detail("green_tail_dangling_dot_in_let", "search synth\nlet c = noise().\n",
                      "Expected effect or IO function name");

  std::cout << (failures == 0 ? "ALL PASS" : "RED") << " failures=" << failures
            << " red_assertions=" << reds << "\n";
  return failures == 0 ? 0 : 1;
}
