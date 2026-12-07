"""GLSL preprocessing + light normalization (pure Python).

Reproduces the parts of the reference JS pipeline (glsl-normalize.js + prepr)
that matter for the Python codegen:
  - strip `#version`
  - object-like `#define` expansion
  - `#ifdef`/`#ifndef`/`#if`/`#elif`/`#else`/`#endif`: static conditions are
    evaluated; conditions on a *runtime define* are lowered into real GLSL
    `if/else` fed by a uniform of that name
  - capture `out vec4 X;` -> global `vec4 X;` + record X in outputs
  - capture `in vecN Y;` varyings (dropped; codegen maps them to ctx.uv)

Unlike the JS normalizer we do NOT rewrite `uint`/`uvec`->`int`/`vec`: the Python
codegen handles unsigned types natively via the bit-exact uintmath runtime.
"""

from __future__ import annotations

import hashlib
import pathlib
import re
import unicodedata

_IDENT = re.compile(r"\b[A-Za-z_]\w*\b")
_DEFINE = re.compile(r"define\s+(\w+)(?:\(|\s|$)")

SHARED_DIRECTORY = "shared/"
INCLUDE_DIGEST_DOMAIN = b"nm-include-v1\x00"
DEFAULT_SHARED_ROOT = pathlib.Path(__file__).resolve().parents[1]

_INCLUDE_LINE_RE = re.compile(r'^[ \t]*#include[ \t]+"(shared/[^"]+)"[ \t]*$')
_ANY_INCLUDE_START_RE = re.compile(r"^[ \t]*#include(?:\b|[^A-Za-z0-9_]|$)")
_GLSL_VERSION_RE = re.compile(r"^[ \t]*#version(?:\b|$)")
_CONTROL_CHAR_RE = re.compile(r"[\x00-\x1f\x7f]")
_WINDOWS_DRIVE_RE = re.compile(r"^[A-Za-z]:")
_WINDOWS_DEVICE_RE = re.compile(
    r"^(con|prn|aux|nul|conin\$|conout\$|com[0-9¹²³]|lpt[0-9¹²³]) *(\.|$)",
    re.IGNORECASE,
)


class PreprocessError(ValueError):
    def __init__(self, message: str, line: int | None = None, column: int = 1) -> None:
        self.line = line
        self.column = column
        super().__init__(message)


def _normalize_include_path(value: str) -> str | None:
    if not isinstance(value, str) or not value:
        return None
    if _CONTROL_CHAR_RE.search(value):
        return None
    unified = unicodedata.normalize("NFC", value).replace("\\", "/")
    if unified.startswith("/") or _WINDOWS_DRIVE_RE.match(unified):
        return None
    segments: list[str] = []
    for segment in unified.split("/"):
        if segment == ".":
            continue
        if segment == "" or segment == "..":
            return None
        if (
            segment[-1] in (".", " ")
            or any(ch in '<>:"|?*' for ch in segment)
            or _WINDOWS_DEVICE_RE.match(segment)
        ):
            return None
        segments.append(segment)
    return "/".join(segments) if segments else None


def _fold_case(name: str) -> str:
    folded: list[str] = []
    for char in name:
        upper = char.upper()
        folded.append(upper if len(upper) == 1 else char)
    return "".join(folded)


def _include_language(include_path: str) -> str | None:
    if include_path.endswith(".glsl"):
        return "glsl"
    if include_path.endswith(".wgsl"):
        return "wgsl"
    return None


def validate_declared_includes(includes: object) -> list[str]:
    """Validate a Portable v2 `includes` declaration array.

    Must be a unique, case-collision-free, normalized-path, UTF-8 lexical-sorted
    list of `shared/*.glsl` or `shared/*.wgsl` paths.
    """
    if includes is None:
        return []
    if not isinstance(includes, list):
        raise PreprocessError("includes must be a list of normalized shared/ shader paths")
    seen: set[str] = set()
    folded_seen: dict[str, str] = {}
    valid: list[str] = []
    for index, entry in enumerate(includes):
        if not isinstance(entry, str) or not entry:
            raise PreprocessError(f"includes.{index} must be a non-empty shared/ shader path")
        normalized = _normalize_include_path(entry)
        if normalized is None or normalized != entry or not entry.startswith(SHARED_DIRECTORY):
            raise PreprocessError(
                f"includes.{index}: {entry!r} must be a normalized shared/ path"
            )
        language = _include_language(entry)
        if language is None or len(entry) <= len(SHARED_DIRECTORY) + len(language) + 1:
            raise PreprocessError(
                f"includes.{index}: {entry!r} must end with .glsl or .wgsl under shared/"
            )
        if entry in seen:
            raise PreprocessError(f"includes.{index}: {entry} is declared more than once")
        folded = _fold_case(entry)
        if folded in folded_seen:
            raise PreprocessError(
                f"includes.{index}: {entry} collides case-insensitively with {folded_seen[folded]}"
            )
        if valid and valid[-1].encode("utf-8") >= entry.encode("utf-8"):
            raise PreprocessError(
                f"includes.{index}: includes must be sorted in UTF-8 lexical order "
                f"({valid[-1]} before {entry})"
            )
        seen.add(entry)
        folded_seen[folded] = entry
        valid.append(entry)
    return valid


def _scan_physical_lines(source: str) -> list[tuple[int, str, str, str]]:
    lines: list[tuple[int, str, str, str]] = []
    pos = 0
    in_block_comment = False
    line_number = 0
    length = len(source)
    while pos < length:
        line_number += 1
        end = pos
        while end < length and source[end] not in ("\n", "\r"):
            end += 1
        body = source[pos:end]
        if end < length:
            if source[end] == "\r" and end + 1 < length and source[end + 1] == "\n":
                eol = "\r\n"
                pos = end + 2
            else:
                eol = source[end]
                pos = end + 1
        else:
            eol = ""
            pos = end

        active_chars: list[str] = []
        index = 0
        body_len = len(body)
        in_string = False
        while index < body_len:
            if in_block_comment:
                if body[index] == "*" and index + 1 < body_len and body[index + 1] == "/":
                    in_block_comment = False
                    index += 2
                else:
                    index += 1
                continue
            if not in_string and body[index] == "/" and index + 1 < body_len and body[index + 1] == "*":
                in_block_comment = True
                index += 2
                continue
            if not in_string and body[index] == "/" and index + 1 < body_len and body[index + 1] == "/":
                break
            if body[index] == '"':
                in_string = not in_string
            active_chars.append(body[index])
            index += 1
        lines.append((line_number, body, eol, "".join(active_chars)))
    return lines


def expand_shared_includes(
    source: str,
    *,
    shared_root: pathlib.Path | None = None,
    file_map: dict[str, str | bytes] | None = None,
    stage_path: str = "<source>",
    language: str = "glsl",
) -> tuple[str, tuple[str, ...]]:
    """Expand whole-line `#include "shared/<name>.glsl"` directives recursively.

    Fails closed on malformed directives, path traversal, trailing tokens or
    comments, language mismatches, missing files, duplicate includes, cycles,
    and active `#version` directives inside included files.
    """
    root = (shared_root or DEFAULT_SHARED_ROOT).resolve()
    included: list[str] = []
    included_set: set[str] = set()

    def load_include(target: str, line_number: int) -> str:
        if file_map is not None:
            if target not in file_map:
                raise PreprocessError(f"missing shared shader {target}", line_number)
            raw = file_map[target]
            if isinstance(raw, bytes):
                try:
                    return raw.decode("utf-8")
                except UnicodeDecodeError as error:
                    raise PreprocessError(f"{target} must be valid UTF-8", line_number) from error
            return raw
        candidate = (root / target).resolve()
        shared_dir = (root / "shared").resolve()
        try:
            candidate.relative_to(shared_dir)
        except ValueError as error:
            raise PreprocessError(f"invalid include path {target!r}", line_number) from error
        if not candidate.is_file():
            raise PreprocessError(f"missing shared shader {target}", line_number)
        return candidate.read_text(encoding="utf-8")

    def expand_text(
        current_path: str,
        current_source: str,
        stack: list[str],
        is_included: bool,
    ) -> str:
        out: list[str] = []
        for line_number, body, eol, active in _scan_physical_lines(current_source):
            if active.strip():
                if is_included and language == "glsl" and _GLSL_VERSION_RE.match(active):
                    raise PreprocessError(
                        f"{current_path}:{line_number}: included GLSL files may not contain #version",
                        line_number,
                    )
                if _ANY_INCLUDE_START_RE.match(active):
                    match = _INCLUDE_LINE_RE.match(body)
                    if not match:
                        raise PreprocessError(
                            f"{current_path}:{line_number}: malformed #include directive; "
                            f'expected whole-line #include "shared/<name>.{language}"',
                            line_number,
                        )
                    target = match.group(1)
                    normalized = _normalize_include_path(target)
                    if (
                        normalized is None
                        or normalized != target
                        or not target.startswith(SHARED_DIRECTORY)
                    ):
                        raise PreprocessError(
                            f"{current_path}:{line_number}: invalid include path {target!r}",
                            line_number,
                        )
                    target_lang = _include_language(target)
                    if target_lang != language:
                        raise PreprocessError(
                            f"{current_path}:{line_number}: {language} stage cannot include {target}",
                            line_number,
                        )
                    if target in stack:
                        chain = " -> ".join([*stack, target])
                        raise PreprocessError(
                            f"{current_path}:{line_number}: include cycle detected ({chain})",
                            line_number,
                        )
                    if target in included_set:
                        raise PreprocessError(
                            f"{current_path}:{line_number}: {target} is included more than once",
                            line_number,
                        )
                    dep_source = load_include(target, line_number)
                    included_set.add(target)
                    included.append(target)
                    expanded_dep = expand_text(target, dep_source, [*stack, target], True)
                    if expanded_dep.endswith("\n"):
                        out.append(expanded_dep)
                    else:
                        out.append(expanded_dep + eol)
                    continue
            out.append(body + eol)
        return "".join(out)

    expanded = expand_text(stage_path, source, [stage_path], False)
    return expanded, tuple(sorted(included, key=lambda item: item.encode("utf-8")))


def include_digest(
    stage_path: str,
    stage_bytes: bytes | str,
    dependencies: list[tuple[str, bytes | str]] | tuple[tuple[str, bytes | str], ...] = (),
) -> str:
    """Compute the deterministic `nm-include-v1\\0` SHA-256 framing digest."""
    hasher = hashlib.sha256()
    hasher.update(INCLUDE_DIGEST_DOMAIN)

    def update_framed(payload: bytes | str) -> None:
        raw = payload if isinstance(payload, bytes) else payload.encode("utf-8")
        hasher.update(len(raw).to_bytes(8, "big"))
        hasher.update(raw)

    update_framed(stage_path)
    update_framed(stage_bytes)

    by_path: dict[str, bytes | str] = {}
    for dep_path, dep_bytes in dependencies:
        by_path[dep_path] = dep_bytes
    for dep_path in sorted(by_path.keys(), key=lambda item: item.encode("utf-8")):
        update_framed(dep_path)
        update_framed(by_path[dep_path])
    return hasher.hexdigest()


def _strip_comments(source: str) -> str:
    """Remove block and line comments before preprocessing. The tokenizer strips
    comments too, but the preprocessor runs first on raw text — a `//` comment
    trailing a `#define` value (e.g. `#define MAX_PAIRS 32  // ...`) would
    otherwise be captured into the macro and comment out every later expansion.
    GLSL has no string literals, so this is unambiguous."""
    source = re.sub(r"/\*.*?\*/", " ", source, flags=re.DOTALL)
    source = re.sub(r"//[^\n]*", "", source)
    return source


def normalize(
    source: str,
    runtime_defines: dict | None = None,
    *,
    shared_root: pathlib.Path | None = None,
    file_map: dict[str, str | bytes] | None = None,
) -> dict:
    runtime_defines = runtime_defines or {}
    if "#include" in source:
        source, _ = expand_shared_includes(
            source,
            shared_root=shared_root,
            file_map=file_map,
        )
    body = _preprocess(_strip_comments(source), runtime_defines)

    out_lines = []
    outputs = []
    varyings = []
    varying_types = {}
    for line in body.split("\n"):
        m = re.match(r"\s*out\s+(\w+)\s+(\w+)\s*;\s*$", line)
        if m:
            outputs.append(m.group(2))
            out_lines.append(f"{m.group(1)} {m.group(2)};")
            continue
        # MRT declarations carry an explicit `layout(location=N)` qualifier
        # ahead of `out`: `layout(location = 1) out vec4 geoOut;`. The parser
        # already discards the layout(...) prefix and recovers `out` from the
        # surviving qualifier list (frontend/parser.py's qualifiers()), so
        # this branch only needs to grow the `outputs` census -- it
        # deliberately leaves the line itself untouched, exactly like the
        # catch-all branch below would have for it, so no already-pinned
        # corpus entry's normalized bytes/hash can move under this fix.
        #
        # The JS authority builds its own `outputNames` by sorting declared
        # outputs BY location (scripts/upstream/compile-glsl.js: `[
        # ...normalized.outputLocations].sort((a,b) => a.location -
        # b.location)`), not by declaration order. Every pinned upstream MRT
        # source declares locations 0,1,2[,3] in strictly ascending source
        # order (verified across every `layout(location` occurrence in the
        # upstream tree), so appending in source order always agrees with
        # sorting by location today -- but this is a real authority rule,
        # not a coincidence to leave unchecked. When the location is the
        # literal, unambiguous `location = N` form, assert N against this
        # output's own ascending position instead of trusting source order
        # blindly; an unrecognized layout(...) shape (no other one appears
        # anywhere in the corpus) falls back to the same source-order
        # append as before.
        m = re.match(r"\s*layout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*out\s+(\w+)\s+(\w+)\s*;\s*$", line)
        if m:
            location = int(m.group(1))
            if location != len(outputs):
                raise PreprocessError(
                    f"output {m.group(3)!r} declares layout(location = {location}) "
                    f"but is the {len(outputs)}-th declared output; the JS authority "
                    "sorts its own outputNames by location, so a mismatch here would "
                    "silently reorder which destination each output's writes land in")
            outputs.append(m.group(3))
            out_lines.append(line)
            continue
        m = re.match(r"\s*layout\s*\([^)]*\)\s*out\s+(\w+)\s+(\w+)\s*;\s*$", line)
        if m:
            outputs.append(m.group(2))
            out_lines.append(line)
            continue
        m = re.match(r"\s*(?:flat\s+)?in\s+(\w+)\s+(\w+)\s*;\s*$", line)
        if m:
            varyings.append(m.group(2))
            varying_types[m.group(2)] = m.group(1)
            continue  # codegen maps varyings to ctx.uv
        out_lines.append(line)

    # Declare runtime-define uniforms (they were lowered to runtime branches).
    # `t` is the canonical GLSL scalar type name the caller asked for -- pass
    # it straight through for anything we recognize (float/int/bool) instead
    # of collapsing every non-float dynamic define to int. A bare `#if NAME`
    # or a plain `if (NAME)` statement (e.g. synth/curl's `if (RIDGES)`)
    # requires a real `bool` uniform: GLSL has no implicit int->bool
    # conversion in a condition, unlike a preprocessor-substituted literal.
    _RUNTIME_DEFINE_GLSL_TYPES = {"float", "int", "bool"}
    decls = "".join(
        f"uniform {t if t in _RUNTIME_DEFINE_GLSL_TYPES else 'int'} {name};\n"
        for name, t in runtime_defines.items() if isinstance(t, str))
    return {"source": decls + "\n".join(out_lines), "outputs": outputs or ["fragColor"],
            "varyings": varyings, "varying_types": varying_types}


def _preprocess(source: str, runtime_defines: dict) -> list:
    out = []
    # Literal values select an audited metadata default at preprocessing time;
    # only string ``int``/``float`` entries describe dynamic uniform defines.
    defines: dict[str, str] = {name: ("true" if value else "false") if isinstance(value, bool) else str(value)
                               for name, value in runtime_defines.items()
                               if isinstance(value, (int, float, bool))}
    dynamic_defines = {name: value for name, value in runtime_defines.items() if isinstance(value, str)}
    stack = []  # frames: {"kind": "static"|"runtime"|"include_all", "active", "taken", "outer"}
    depth = [0]  # brace nesting of emitted content; list for closure mutation

    def emitting():
        return all(f["active"] for f in stack)

    def emit(line):
        out.append(line)
        depth[0] += line.count("{") - line.count("}")

    def evaluated(directive: str, head: str, line: int, outer: bool) -> bool:
        if not outer:
            return False
        try:
            return _eval(directive, head, defines, runtime_defines)
        except PreprocessError as error:
            raise PreprocessError(str(error), line) from error

    for line_number, raw in enumerate(source.split("\n"), start=1):
        s = raw.strip()
        if s.startswith("#"):
            d = s[1:].strip()
            head = d.split()[0] if d else ""
            if head == "version" or head in ("extension", "pragma", "line"):
                continue
            if head == "define":
                if emitting() and not re.match(r"define\s+\w+\(", d):  # object-like only
                    m = re.match(r"define\s+(\w+)(?:\s+(.*))?$", d)
                    if m:
                        defines[m.group(1)] = (m.group(2) or "").strip()
                continue
            if head == "undef":
                if emitting():
                    defines.pop(d.split()[1], None)
                continue
            if head in ("ifdef", "ifndef", "if"):
                outer = emitting()
                if outer and _cond_runtime(d, head, dynamic_defines):
                    if depth[0] == 0:
                        # A runtime #if at global scope gates whole declarations
                        # (e.g. conditionally-compiled functions), which can't be
                        # a runtime `if`. Include ALL branches — the transpiled
                        # functions are uniquely named and dispatched at runtime
                        # by a separate statement-scope #if.
                        stack.append({"kind": "include_all", "active": True, "taken": True, "outer": outer, "line": line_number, "else_seen": False})
                    else:
                        emit(f"if ({_glsl_cond(d, head, defines)}) {{")
                        stack.append({"kind": "runtime", "active": True, "taken": True, "outer": outer, "line": line_number, "else_seen": False})
                else:
                    val = evaluated(d, head, line_number, outer)
                    stack.append({"kind": "static", "active": outer and val, "taken": val, "outer": outer, "line": line_number, "else_seen": False})
                continue
            if head == "elif":
                if not stack:
                    raise PreprocessError("#elif without matching conditional", line_number)
                fr = stack[-1]
                if fr["else_seen"]:
                    raise PreprocessError("#elif after #else", line_number)
                if fr["kind"] == "include_all":
                    pass  # every branch is emitted
                elif fr["kind"] == "runtime":
                    emit(f"}} else if ({_glsl_cond(d, 'if', defines)}) {{")
                    fr["active"] = True
                else:
                    if fr["taken"]:
                        fr["active"] = False
                    else:
                        val = evaluated(d, "if", line_number, fr["outer"])
                        fr["active"] = fr["outer"] and val
                        fr["taken"] = fr["taken"] or val
                continue
            if head == "else":
                if not stack:
                    raise PreprocessError("#else without matching conditional", line_number)
                fr = stack[-1]
                if fr["else_seen"]:
                    raise PreprocessError("duplicate #else", line_number)
                fr["else_seen"] = True
                if fr["kind"] == "include_all":
                    pass
                elif fr["kind"] == "runtime":
                    emit("} else {")
                    fr["active"] = True
                else:
                    fr["active"] = fr["outer"] and (not fr["taken"])
                    fr["taken"] = True
                continue
            if head == "endif":
                if not stack:
                    raise PreprocessError("#endif without matching conditional", line_number)
                fr = stack.pop()
                if fr["kind"] == "runtime":
                    emit("}")
                continue
            raise PreprocessError(f"unsupported directive: {head or d}", line_number)
        if emitting():
            emit(_expand(raw, defines))
    if stack:
        raise PreprocessError("unterminated conditional directive", stack[-1]["line"])
    return "\n".join(out)


def _expand(line: str, defines: dict) -> str:
    if not defines:
        return line
    for _ in range(16):
        changed = False

        def repl(m):
            nonlocal changed
            name = m.group(0)
            if name in defines:
                changed = True
                return defines[name]
            return name

        new = _IDENT.sub(repl, line)
        line = new
        if not changed:
            break
    return line


def _cond_runtime(directive: str, head: str, runtime_defines: dict) -> bool:
    # #ifdef/#ifndef are about DEFINEDNESS: a runtime define is always "defined"
    # (bound as a uniform), so those resolve statically. Only `#if <expr on the
    # value>` needs runtime lowering.
    if not runtime_defines or head in ("ifdef", "ifndef"):
        return False
    return any(rd in set(_IDENT.findall(directive)) for rd in runtime_defines)


def _strip_kw(directive: str) -> str:
    return re.sub(r"^(elif|ifdef|ifndef|if)\b\s*", "", directive).strip()


def _glsl_cond(directive: str, head: str, defines: dict) -> str:
    if head == "ifdef":
        return "true"
    if head == "ifndef":
        return "false"
    return _expand(_strip_kw(directive), defines)


def _eval(directive: str, head: str, defines: dict, runtime_defines: dict | None = None) -> bool:
    runtime_defines = runtime_defines or {}
    if head == "ifdef":
        n = directive.split()[1]
        return n in defines or n in runtime_defines
    if head == "ifndef":
        n = directive.split()[1]
        return n not in defines and n not in runtime_defines
    expr = _strip_kw(directive)
    expr = re.sub(r"defined\s*\(\s*(\w+)\s*\)", lambda m: "1" if m.group(1) in defines else "0", expr)
    expr = re.sub(r"defined\s+(\w+)", lambda m: "1" if m.group(1) in defines else "0", expr)
    expr = _expand(expr, defines)
    # Undefined identifiers are zero in GLSL's preprocessor.  Evaluate the
    # remaining tiny integer expression with a parser, never Python eval.
    expr = _IDENT.sub(lambda m: m.group(0) if m.group(0) in ("true", "false") else "0", expr)
    tokens = re.findall(r"0[xX][0-9A-Fa-f]+|\d+|&&|\|\||==|!=|<=|>=|[()!<>+\-*/%]", expr)
    if "".join(tokens) != re.sub(r"\s+", "", expr):
        raise PreprocessError(f"invalid conditional expression: {expr}")
    index = 0

    def primary():
        nonlocal index
        if index >= len(tokens):
            raise PreprocessError("incomplete conditional expression")
        token = tokens[index]
        if token == "!":
            index += 1
            return 0 if primary() else 1
        if token == "(":
            index += 1
            value = logical_or()
            if index >= len(tokens) or tokens[index] != ")":
                raise PreprocessError("unclosed conditional parenthesis")
            index += 1
            return value
        if token in ("true", "false"):
            index += 1
            return int(token == "true")
        try:
            value = int(token, 0)
        except ValueError as error:
            raise PreprocessError(f"invalid conditional token: {token}") from error
        index += 1
        return value

    def product():
        nonlocal index
        value = primary()
        while index < len(tokens) and tokens[index] in ("*", "/", "%"):
            operator = tokens[index]; index += 1; right = primary()
            if operator == "*": value *= right
            elif operator == "/": value = 0 if right == 0 else int(value / right)
            else: value = 0 if right == 0 else value % right
        return value

    def sum_expr():
        nonlocal index
        value = product()
        while index < len(tokens) and tokens[index] in ("+", "-"):
            operator = tokens[index]; index += 1; right = product()
            value = value + right if operator == "+" else value - right
        return value

    def comparison():
        nonlocal index
        value = sum_expr()
        while index < len(tokens) and tokens[index] in ("==", "!=", "<", ">", "<=", ">="):
            operator = tokens[index]; index += 1; right = sum_expr()
            value = int({"==": value == right, "!=": value != right, "<": value < right,
                         ">": value > right, "<=": value <= right, ">=": value >= right}[operator])
        return value

    def logical_and():
        nonlocal index
        value = comparison()
        while index < len(tokens) and tokens[index] == "&&":
            index += 1
            right = comparison()
            value = int(bool(value) and bool(right))
        return value

    def logical_or():
        nonlocal index
        value = logical_and()
        while index < len(tokens) and tokens[index] == "||":
            index += 1
            right = logical_and()
            value = int(bool(value) or bool(right))
        return value

    result = logical_or()
    if index != len(tokens):
        raise PreprocessError("trailing conditional expression tokens")
    return bool(result)
