#!/usr/bin/env python3
"""Extract per-group binding name/kind inventory from compat sources (read only); fail loudly on unknown helpers, unparsable calls, or kind clashes."""

import argparse
import pathlib
import re
import sys

GROUPS = [
    "handoff", "pluginsdk", "kernel32", "widestats", "saves", "tables", "combat",
    "items", "frontend", "network", "ui", "console", "world", "other", "noname", "stash", "host",
]

SEG_PAT = r"(?:[A-Za-z0-9_]+(?:\[[0-9]+\])?|%[0-9]*[A-Za-z])"
GAME_NAME_RE = re.compile(rf"^game\.(fn|slot|field|var|const)\.{SEG_PAT}(?:\.{SEG_PAT})*$")
CORE_NAME_RE = re.compile(rf"^core\.{SEG_PAT}(?:\.{SEG_PAT})*$")
SERVICE_NAME_RE = re.compile(
    rf"^(?:svc|d2rloader|charenv|saves|session|trace|warning)\.{SEG_PAT}(?:\.{SEG_PAT})*$"
)

GAME_PREFIX_KIND = {
    "fn": "fn",
    "slot": "fn",
    "field": "field",
    "var": "var",
    "const": "const",
}

CORE_PREFIX_KIND = {
    "fn": "fn",
    "var": "var",
    "field": "field",
    "const": "const",
}

BIND_ENUM_KIND = {
    "OL_CR_BIND_FN": "fn",
    "OL_CR_BIND_VAR": "var",
    "OL_CR_BIND_FIELD": "field",
    "OL_CR_BIND_CONST": "const",
}

CONCRETE_KINDS = frozenset({"fn", "var", "field", "const"})

# Built-in C seam primitives: helper -> {arity: {name_arg_idx: kind}}.
SEAM_HELPERS = {
    "ol_cr_bindings_get_fn": {2: {1: "fn"}},
    "ol_cr_bindings_get_var": {2: {1: "var"}},
    "ol_cr_bindings_get_field": {2: {1: "field"}},
    "ol_cr_bindings_get_const": {2: {1: "const"}},
    "ol_cr_bindings_is_bound": {3: {1: "enum_arg"}},
    "ol_cr_bindings_get": {4: {1: "any"}},
}

CONTROL_KEYWORDS = frozenset({
    "if", "for", "while", "switch", "catch", "else", "return", "sizeof",
    "alignof", "decltype", "static_assert", "do", "case", "new", "delete",
    "co_await", "co_return", "co_yield", "throw", "noexcept", "requires",
})

DECL_PREFIX_KEYWORDS = frozenset({
    "const", "constexpr", "volatile", "mutable", "static", "inline", "extern",
    "virtual", "explicit", "typename", "class", "struct", "enum", "union",
    "void", "bool", "char", "short", "int", "long", "float", "double",
    "signed", "unsigned", "auto", "size_t", "intptr_t", "uintptr_t",
    "int8_t", "uint8_t", "int16_t", "uint16_t", "int32_t", "uint32_t",
    "int64_t", "uint64_t", "ol_cr_bindings_t", "ol_cr_binding_kind_t",
    "ol_cr_binding_value_t", "ol_cr_required_binding_t", "ol_cr_export_table_t",
})

NON_CALL_PREV = frozenset({"using", "typedef", "struct", "class", "enum", "namespace", "&", "~"})

METHOD_BINDING_NAMES = frozenset({
    "get_fn", "get_var", "get_field", "get_const",
    "ol_cr_bindings_get_fn", "ol_cr_bindings_get_var",
    "ol_cr_bindings_get_field", "ol_cr_bindings_get_const",
    "ol_cr_bindings_is_bound", "ol_cr_bindings_get",
})

TOKEN_RE = re.compile(
    r"""
    (?P<ws>\s+)
  | (?P<lcomment>//[^\n]*)
  | (?P<bcomment>/\*.*?\*/)
  | (?P<pp>^[ \t]*\#(?:[^\\\n]|\\[^\n])*(?:\\\r?\n(?:[^\\\n]|\\[^\n])*)*)
  | (?P<str>(?:u8|u|U|L)?"(?:\\.|[^"\\\n])*")
  | (?P<chr>'(?:\\.|[^'\\\n])+')
  | (?P<ident>[A-Za-z_][A-Za-z0-9_]*)
  | (?P<num>[0-9][A-Za-z0-9_.']*)
  | (?P<op>::|->|\.\.\.|==|!=|<=|>=|.)
    """,
    re.VERBOSE | re.DOTALL | re.MULTILINE,
)

DEFINE_RE = re.compile(r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)(\(([^)]*)\))?(.*)$", re.DOTALL)


def tokenize_raw(text, base_line=1):
    toks = []
    line = base_line
    for m in TOKEN_RE.finditer(text):
        kind = m.lastgroup
        val = m.group()
        if kind in ("ws", "lcomment", "bcomment", "pp"):
            line += val.count("\n")
            continue
        if kind == "str":
            s = val[val.index('"') + 1:-1]
            if toks and toks[-1][0] == "str":
                toks[-1] = ("str", toks[-1][1] + s, toks[-1][2])
            else:
                toks.append(("str", s, line))
            continue
        toks.append((kind, val, line))
    return toks


def tokenize_file(text):
    toks = []
    macros = []
    line = 1
    for m in TOKEN_RE.finditer(text):
        kind = m.lastgroup
        val = m.group()
        if kind in ("ws", "lcomment", "bcomment"):
            line += val.count("\n")
            continue
        if kind == "pp":
            dm = DEFINE_RE.match(val)
            if dm:
                mname = dm.group(1)
                param_group = dm.group(2)
                param_str = dm.group(3)
                body_str = dm.group(4).replace("\\\r\n", "\n").replace("\\\n", "\n")
                params = None
                if param_group is not None:
                    params = [p.strip() for p in param_str.split(",") if p.strip() and p.strip() != "..."]
                body_toks = tokenize_raw(body_str, base_line=line)
                macros.append((mname, params, body_toks, line))
            line += val.count("\n")
            continue
        if kind == "str":
            s = val[val.index('"') + 1:-1]
            if toks and toks[-1][0] == "str":
                toks[-1] = ("str", toks[-1][1] + s, toks[-1][2])
            else:
                toks.append(("str", s, line))
            continue
        toks.append((kind, val, line))
    return toks, macros


def is_binding_name(s):
    return bool(GAME_NAME_RE.match(s) or CORE_NAME_RE.match(s))


def is_valid_helper_literal(s):
    return is_binding_name(s) or bool(SERVICE_NAME_RE.match(s))


def prefix_kind_of(name):
    m = GAME_NAME_RE.match(name)
    if m:
        return GAME_PREFIX_KIND[m.group(1)]
    if CORE_NAME_RE.match(name):
        return CORE_PREFIX_KIND.get(name.split(".")[1])
    return None


def match_delim(toks, start, open_ch, close_ch):
    depth = 0
    for i in range(start, len(toks)):
        v = toks[i][1]
        if v == open_ch:
            depth += 1
        elif v == close_ch:
            depth -= 1
            if depth == 0:
                return i
    return None


def match_angle(toks, start):
    angle = 0
    paren = 0
    bracket = 0
    for i in range(start, len(toks)):
        v = toks[i][1]
        if v == "(":
            paren += 1
        elif v == ")":
            if paren == 0:
                return None
            paren -= 1
        elif v == "[":
            bracket += 1
        elif v == "]":
            if bracket == 0:
                return None
            bracket -= 1
        elif paren == 0 and bracket == 0:
            if v == "<":
                angle += 1
            elif v == ">":
                angle -= 1
                if angle == 0:
                    return i
            elif v in (";", "{", "}"):
                return None
    return None


def split_top_level(toks, start, end):
    if start >= end:
        return []
    args = []
    cur = start
    p = b = c = 0
    for i in range(start, end):
        v = toks[i][1]
        if v == "(":
            p += 1
        elif v == ")":
            p -= 1
        elif v == "[":
            b += 1
        elif v == "]":
            b -= 1
        elif v == "{":
            c += 1
        elif v == "}":
            c -= 1
        elif v == "," and p == 0 and b == 0 and c == 0:
            args.append((cur, i))
            cur = i + 1
    args.append((cur, end))
    return args


def extract_param_name(toks, start, end):
    p = b = c = 0
    for i in range(start, end):
        v = toks[i][1]
        if v == "(":
            p += 1
        elif v == ")":
            p -= 1
        elif v == "[":
            b += 1
        elif v == "]":
            b -= 1
        elif v == "{":
            c += 1
        elif v == "}":
            c -= 1
        elif v == "=" and p == 0 and b == 0 and c == 0:
            end = i
            break
    # Extract identifier from array-ref or fn-ptr parameters like `const T (&...sets)[N]`.
    for i in range(start, end):
        if toks[i][1] == "(":
            rp = match_delim(toks, i, "(", ")")
            if rp is not None and rp < end:
                inner = [toks[k][1] for k in range(i + 1, rp) if toks[k][0] == "ident"]
                if inner:
                    return inner[-1]
    while end > start and toks[end - 1][1] == "]":
        depth = 0
        j = end - 1
        while j >= start:
            if toks[j][1] == "]":
                depth += 1
            elif toks[j][1] == "[":
                depth -= 1
                if depth == 0:
                    end = j
                    break
            j -= 1
        else:
            break
    if end > start and toks[end - 1][0] == "ident":
        return toks[end - 1][1]
    return None


def parse_param_list(toks, lp, rp):
    params = []
    for a, b in split_top_level(toks, lp + 1, rp):
        if b == a + 1 and toks[a][1] == "void":
            continue
        params.append(extract_param_name(toks, a, b))
    return params


def find_callables(toks, macros):
    callables = []
    def_name_indices = set()
    n = len(toks)
    i = 0
    while i < n:
        kind, val, line = toks[i]
        # Named lambda: `ident = [capture]<...>(params) [-> Ret] { body }`.
        if kind == "ident" and i + 2 < n and toks[i + 1][1] == "=" and toks[i + 2][1] == "[":
            rb = match_delim(toks, i + 2, "[", "]")
            if rb is not None:
                j = rb + 1
                if j < n and toks[j][1] == "<":
                    ra = match_angle(toks, j)
                    if ra is not None:
                        j = ra + 1
                params = []
                if j < n and toks[j][1] == "(":
                    rp = match_delim(toks, j, "(", ")")
                    if rp is not None:
                        params = parse_param_list(toks, j, rp)
                        j = rp + 1
                while j < n and toks[j][1] not in ("{", ";"):
                    j += 1
                if j < n and toks[j][1] == "{":
                    rc = match_delim(toks, j, "{", "}")
                    if rc is not None:
                        callables.append({
                            "name": val,
                            "params": params,
                            "toks": toks,
                            "body_start": j + 1,
                            "body_end": rc,
                            "is_macro": False,
                            "line": line,
                        })
                        def_name_indices.add(i)
        # Function or constructor definition: `ident(params) [qualifiers / : init] { body }`.
        if kind == "ident" and val not in CONTROL_KEYWORDS and i + 1 < n and toks[i + 1][1] == "(":
            prev_val = toks[i - 1][1] if i > 0 else ""
            if prev_val not in (".", "->", "=", ",", "(", "return", "!", "?", "+", "-", "/", "%", "["):
                rp = match_delim(toks, i + 1, "(", ")")
                if rp is not None:
                    j = rp + 1
                    brace = None
                    saw_colon = False
                    while j < n:
                        v = toks[j][1]
                        if v == "{":
                            brace = j
                            break
                        if v in (";", "=", ")", "}", "[", "]", "!", "?", "|", "^"):
                            break
                        if v == "," and not saw_colon:
                            break
                        if v == ":":
                            saw_colon = True
                        if v == "(":
                            inner_rp = match_delim(toks, j, "(", ")")
                            if inner_rp is None:
                                break
                            j = inner_rp + 1
                            continue
                        if v == "<":
                            ra = match_angle(toks, j)
                            if ra is not None:
                                j = ra + 1
                                continue
                        j += 1
                    if brace is not None:
                        rc = match_delim(toks, brace, "{", "}")
                        if rc is not None:
                            params = parse_param_list(toks, i + 1, rp)
                            callables.append({
                                "name": val,
                                "params": params,
                                "toks": toks,
                                "body_start": brace + 1,
                                "body_end": rc,
                                "is_macro": False,
                                "line": line,
                            })
                            def_name_indices.add(i)
        i += 1
    for mname, params, body_toks, line in macros:
        callables.append({
            "name": mname,
            "params": params if params is not None else [],
            "toks": body_toks,
            "body_start": 0,
            "body_end": len(body_toks),
            "is_macro": True,
            "line": line,
        })
    return callables, def_name_indices


def looks_like_prototype(toks, lp, rp):
    j = rp + 1
    while j < len(toks) and toks[j][1] in ("const", "noexcept", "override", "final", "volatile"):
        j += 1
    if j >= len(toks) or toks[j][1] != ";":
        return False
    args = split_top_level(toks, lp + 1, rp)
    if not args:
        return False
    if any(toks[k][0] == "str" for k in range(lp + 1, rp)):
        return False
    return all(a < b and toks[a][1] in DECL_PREFIX_KEYWORDS for a, b in args)


def parse_call_at(toks, i, helper_name, def_name_indices, direct_init_types):
    if i in def_name_indices:
        return None
    if i > 0:
        prev_val = toks[i - 1][1]
        if prev_val in NON_CALL_PREV:
            return None
        if prev_val in (".", "->") and helper_name not in METHOD_BINDING_NAMES:
            return None
    n = len(toks)
    j = i + 1
    if helper_name in direct_init_types and j + 1 < n and toks[j][0] == "ident" and toks[j + 1][1] == "(":
        j = j + 1
    elif j < n and toks[j][1] == "<":
        ra = match_angle(toks, j)
        if ra is None:
            for k in range(j + 1, min(n, j + 20)):
                if toks[k][1] in (";", "{", "}"):
                    break
                if toks[k][0] == "str" and is_binding_name(toks[k][1]):
                    return ("error", f"unclosed template argument list in call to {helper_name!r}")
            return None
        j = ra + 1
    if j >= n or toks[j][1] != "(":
        return None
    rp = match_delim(toks, j, "(", ")")
    if rp is None:
        return ("error", f"unclosed '(' in call to {helper_name!r}")
    if looks_like_prototype(toks, j, rp):
        return None
    return ("call", split_top_level(toks, j + 1, rp), j, rp)


def combine_kinds(k1, k2):
    if k1 is None:
        return k2
    if k2 is None or k1 == k2:
        return k1
    if k1 == "any":
        return k2
    if k2 == "any":
        return k1
    return "prefix"


def is_param_member_expr(toks, a, b, param_set, loop_vars):
    if a >= b or toks[a][0] != "ident":
        return False
    root = toks[a][1]
    if root not in param_set and root not in loop_vars:
        return False
    if b == a + 1:
        return root in loop_vars
    k = a + 1
    if k < b and toks[k][1] == "[":
        rb = match_delim(toks, k, "[", "]")
        if rb is None or rb >= b:
            return False
        k = rb + 1
    return k + 2 == b and toks[k][1] in (".", "->") and toks[k + 1][0] == "ident"


RANGE_ALGORITHMS = frozenset({
    "all_of", "any_of", "none_of", "for_each", "for_each_n",
    "find_if", "find_if_not", "count_if", "copy_if", "remove_if",
    "transform",
})


def parse_lambda_params(toks, a, b):
    if a >= b or toks[a][1] != "[":
        return None
    rb = match_delim(toks, a, "[", "]")
    if rb is None or rb >= b:
        return None
    j = rb + 1
    if j < b and toks[j][1] == "<":
        ra = match_angle(toks, j)
        if ra is None or ra >= b:
            return None
        j = ra + 1
    if j >= b or toks[j][1] != "(":
        return None
    rp = match_delim(toks, j, "(", ")")
    if rp is None or rp >= b:
        return None
    params = [p for p in parse_param_list(toks, j, rp) if p]
    j = rp + 1
    while j < b and toks[j][1] not in ("{", ";"):
        j += 1
    if j >= b or toks[j][1] != "{":
        return None
    rc = match_delim(toks, j, "{", "}")
    if rc is None or rc >= b:
        return None
    return params


def find_loop_vars_over(toks, start, end, source_names):
    out = set()
    sources = set(source_names)
    changed = True
    while changed:
        changed = False
        i = start
        while i < end:
            if toks[i][1] == "for" and i + 1 < end and toks[i + 1][1] == "(":
                rp = match_delim(toks, i + 1, "(", ")")
                if rp is not None and rp < end:
                    sep = None
                    for k in range(i + 2, rp):
                        if toks[k][1] in (":", "="):
                            sep = k
                            break
                    if sep is not None and sep > i + 2:
                        lvars = []
                        if toks[sep - 1][0] == "ident":
                            lvars.append(toks[sep - 1][1])
                        elif toks[sep][1] == ":" and toks[sep - 1][1] == "]":
                            lb = sep - 2
                            while lb >= i + 2 and toks[lb][1] != "[":
                                lb -= 1
                            if lb >= i + 2 and toks[lb][1] == "[":
                                lvars.extend(
                                    toks[k][1] for k in range(lb + 1, sep - 1) if toks[k][0] == "ident"
                                )
                        if lvars:
                            rhs_end = rp
                            for k in range(sep + 1, rp):
                                if toks[k][1] == ";":
                                    rhs_end = k
                                    break
                            rhs_idents = {toks[k][1] for k in range(sep + 1, rhs_end) if toks[k][0] == "ident"}
                            if rhs_idents & sources:
                                for lv in lvars:
                                    if lv not in out:
                                        out.add(lv)
                                        sources.add(lv)
                                        changed = True
            elif toks[i][0] == "ident" and toks[i][1] in RANGE_ALGORITHMS and i + 1 < end and toks[i + 1][1] == "(":
                rp = match_delim(toks, i + 1, "(", ")")
                if rp is not None and rp < end:
                    args = split_top_level(toks, i + 2, rp)
                    for idx in range(1, len(args)):
                        lparams = parse_lambda_params(toks, args[idx][0], args[idx][1])
                        if not lparams:
                            continue
                        prev_idents = {
                            toks[k][1]
                            for a, b in args[:idx]
                            for k in range(a, b)
                            if toks[k][0] == "ident"
                        }
                        if prev_idents & sources:
                            for lv in lparams:
                                if lv not in out:
                                    out.add(lv)
                                    sources.add(lv)
                                    changed = True
            i += 1
    return out


def discover_group_helpers(file_data):
    discovered = {h: {ar: dict(spec) for ar, spec in overloads.items()} for h, overloads in SEAM_HELPERS.items()}
    direct_init_types = set()
    changed = True
    while changed:
        changed = False
        for fd in file_data:
            for c in fd["callables"]:
                if not any(c["params"]):
                    continue
                param_idx = {p: idx for idx, p in enumerate(c["params"]) if p}
                arity = len(c["params"])
                btoks = c["toks"]
                bstart, bend = c["body_start"], c["body_end"]
                def_set = set() if c["is_macro"] else fd["def_name_indices"]
                for i in range(bstart, bend):
                    if btoks[i][0] != "ident":
                        continue
                    h = btoks[i][1]
                    if h not in discovered:
                        continue
                    parsed = parse_call_at(btoks, i, h, def_set, direct_init_types)
                    if not parsed or parsed[0] != "call":
                        continue
                    _, args, _, _ = parsed
                    spec = discovered[h].get(len(args))
                    if spec is None:
                        continue
                    for aidx, akind in spec.items():
                        if aidx >= len(args):
                            continue
                        as_, ae = args[aidx]
                        if ae == as_ + 1 and btoks[as_][0] == "ident":
                            pname = btoks[as_][1]
                            if pname in param_idx:
                                pidx = param_idx[pname]
                                use_kind = akind
                                if akind == "enum_arg":
                                    if len(args) >= 3 and args[2][1] == args[2][0] + 1:
                                        use_kind = BIND_ENUM_KIND.get(btoks[args[2][0]][1], "prefix")
                                    else:
                                        use_kind = "prefix"
                                overloads = discovered.setdefault(c["name"], {})
                                entry = overloads.setdefault(arity, {})
                                merged = combine_kinds(entry.get(pidx), use_kind)
                                if entry.get(pidx) != merged:
                                    entry[pidx] = merged
                                    changed = True
                                    if not c["is_macro"] and c["name"][:1].isupper():
                                        direct_init_types.add(c["name"])
    return discovered, direct_init_types


def ternary_literals(toks, a, b):
    p = br = c = 0
    qpos = cpos = None
    for k in range(a, b):
        v = toks[k][1]
        if v == "(":
            p += 1
        elif v == ")":
            p -= 1
        elif v == "[":
            br += 1
        elif v == "]":
            br -= 1
        elif v == "{":
            c += 1
        elif v == "}":
            c -= 1
        elif p == 0 and br == 0 and c == 0:
            if v == "?" and qpos is None:
                qpos = k
            elif v == ":" and qpos is not None and cpos is None:
                cpos = k
    if qpos is None or cpos is None:
        return None
    if cpos == qpos + 2 and toks[qpos + 1][0] == "str" and b == cpos + 2 and toks[cpos + 1][0] == "str":
        return [toks[qpos + 1][1], toks[cpos + 1][1]]
    return None


def collect_literal_tables_and_vars(toks, start, end, lit_macros=frozenset()):
    lit_vars = set()
    lit_tables = set()
    n = min(end, len(toks))
    i = start
    while i < n:
        if toks[i][1] == "=" and i > start:
            lhs = i - 1
            is_array = False
            while lhs >= start and toks[lhs][1] == "]":
                is_array = True
                depth = 0
                while lhs >= start:
                    if toks[lhs][1] == "]":
                        depth += 1
                    elif toks[lhs][1] == "[":
                        depth -= 1
                        if depth == 0:
                            lhs -= 1
                            break
                    lhs -= 1
            if lhs >= start and toks[lhs][0] == "ident":
                vname = toks[lhs][1]
                rhs_start = i + 1
                p = b = c = 0
                rhs_end = n
                for k in range(rhs_start, n):
                    v = toks[k][1]
                    if v == "(":
                        p += 1
                    elif v == ")":
                        p -= 1
                    elif v == "[":
                        b += 1
                    elif v == "]":
                        b -= 1
                    elif v == "{":
                        c += 1
                    elif v == "}":
                        c -= 1
                    elif v == ";" and p == 0 and b == 0 and c == 0:
                        rhs_end = k
                        break
                strs = [toks[k][1] for k in range(rhs_start, rhs_end) if toks[k][0] == "str"]
                valid_strs = [s for s in strs if is_valid_helper_literal(s)]
                has_lit_macro = bool(lit_macros) and any(
                    toks[k][0] == "ident" and toks[k][1] in lit_macros for k in range(rhs_start, rhs_end)
                )
                if is_array or (rhs_start < rhs_end and toks[rhs_start][1] == "{"):
                    if valid_strs or has_lit_macro:
                        lit_tables.add(vname)
                elif rhs_end == rhs_start + 1 and (
                    (toks[rhs_start][0] == "str" and valid_strs) or has_lit_macro
                ):
                    lit_vars.add(vname)
                else:
                    tern = ternary_literals(toks, rhs_start, rhs_end)
                    if tern is not None and all(is_valid_helper_literal(s) for s in tern):
                        lit_vars.add(vname)
        i += 1
    return lit_vars, lit_tables


def collect_snprintf_buffers(toks, start, end, group, expansions):
    bufs = {}
    for i in range(start, end):
        if toks[i][0] == "ident" and toks[i][1] in ("snprintf", "_snprintf"):
            if i + 1 < end and toks[i + 1][1] == "(":
                rp = match_delim(toks, i + 1, "(", ")")
                if rp is None or rp >= end:
                    continue
                args = split_top_level(toks, i + 2, rp)
                if len(args) >= 3:
                    a0s, a0e = args[0]
                    a2s, a2e = args[2]
                    if a0e == a0s + 1 and toks[a0s][0] == "ident" and a2e == a2s + 1 and toks[a2s][0] == "str":
                        fmt = toks[a2s][1]
                        if (group, fmt) in expansions:
                            bufs[toks[a0s][1]] = fmt
    return bufs


def enclosing_helper(toks, i):
    depth = 0
    j = i - 1
    while j >= 0:
        kind, val, _ = toks[j]
        if val in (")", "]"):
            depth += 1
        elif val in ("(", "["):
            if depth == 0:
                if val == "[":
                    return "<index>"
                k = j - 1
                if k >= 0 and toks[k][1] == ">":
                    angle = 0
                    paren = 0
                    while k >= 0:
                        tv = toks[k][1]
                        if tv == ")":
                            paren += 1
                        elif tv == "(":
                            paren -= 1
                        elif paren == 0:
                            if tv == ">":
                                angle += 1
                            elif tv == "<":
                                angle -= 1
                                if angle == 0:
                                    k -= 1
                                    break
                        k -= 1
                if k >= 0 and toks[k][0] == "ident":
                    if k >= 1 and toks[k - 1][0] == "ident" and toks[k - 1][1] not in ("return", "else", "case"):
                        return toks[k - 1][1]
                    return toks[k][1]
                return "<expr>"
            depth -= 1
        elif depth == 0 and val in (";", "{", "}", "="):
            return "<init>"
        j -= 1
    return "<init>"


def named_literal_var(toks, i):
    """`name = "literal";`: the name stands for the literal wherever the same stream uses it."""
    if 2 <= i and i + 1 < len(toks) and toks[i - 1][1] == "=" and toks[i - 2][0] == "ident" and toks[i + 1][1] == ";":
        return toks[i - 2][1]
    return None


def adjacent_enum_kind(toks, i):
    if i + 2 < len(toks) and toks[i + 1][1] == "," and toks[i + 2][0] == "ident":
        return BIND_ENUM_KIND.get(toks[i + 2][1])
    return None


def fmt_toks(toks, a, b):
    s = " ".join(toks[k][1] for k in range(a, min(b, a + 12)))
    if b > a + 12:
        s += " ..."
    return s


def innermost_callable(callables, idx):
    best = None
    best_span = None
    for c in callables:
        if c["is_macro"]:
            continue
        if c["body_start"] <= idx < c["body_end"]:
            span = c["body_end"] - c["body_start"]
            if best_span is None or span < best_span:
                best = c
                best_span = span
    return best


def helper_kind_for(helper, group, helper_override, discovered):
    overloads = discovered.get(helper)
    if overloads:
        kinds = {k for spec in overloads.values() for k in spec.values() if k != "enum_arg"}
        if len(kinds) == 1:
            return next(iter(kinds))
        if kinds:
            return "prefix"
        return "enum_arg"
    return helper_override.get(f"{helper}@{group}", helper_override.get(helper))


def scan_built_names(fam_dir, spec_path):
    """Names a host family builds as prefix + Names[i].name + '.' + member, from tools/built_names.tsv."""
    hits, errors = [], []
    for row in pathlib.Path(spec_path).read_text().splitlines():
        if not row or row.startswith("#"):
            continue
        group, rel, array, prefix, kind, members = row.split("\t")[:6]
        path = fam_dir / rel
        text = path.read_text(encoding="utf-8", errors="replace") if path.is_file() else ""
        if f'"{prefix}"' not in text:
            errors.append(f"built name prefix {prefix!r} not found in {path}")
            continue
        m = re.search(r"\b" + re.escape(array) + r"\[\]\s*=\s*\{(.*?)\n\};", text, re.S)
        if not m:
            errors.append(f"built name array {array} not found in {path}")
            continue
        entries = [re.split(r"\s*,\s*", e.strip()) for e in re.findall(r"\{([^{}]*)\}", m.group(1))]
        line = text[:m.start()].count("\n") + 1
        for fields in entries:
            if not fields[0].startswith('"'):
                continue
            name = fields[0].strip('"')
            for member in members.split(","):
                member, _, cond = member.partition("@")
                if cond:
                    idx, _, allowed = cond.partition("=")
                    value = fields[int(idx)] if int(idx) < len(fields) else ""
                    if value not in allowed.split("|"):
                        continue
                hits.append((f"{prefix}{name}.{member}", kind, "built_names.tsv", f"{rel}:{line}"))
    return hits, errors


def scan_group(src_root, group, helper_override, expansions, dynamic_out, gdir=None):
    if gdir is None:
        dirs = [src_root / group]
    elif isinstance(gdir, (list, tuple)):
        dirs = list(gdir)
    else:
        dirs = [gdir]
    dirs = [d for d in dirs if d.is_dir()]
    if not dirs:
        return [], []
    file_data = []
    group_lit_macros = set()
    for d in dirs:
        for path in sorted(d.rglob("*")):
            if path.suffix not in (".cpp", ".hpp", ".h", ".inc"):
                continue
            rel = str(path.relative_to(src_root))
            text = path.read_text(encoding="utf-8", errors="replace")
            toks, macros = tokenize_file(text)
            callables, def_name_indices = find_callables(toks, macros)
            lit_macros = {
                mname for mname, params, body_toks, _ in macros
                if params is None and any(t[0] == "str" and is_valid_helper_literal(t[1]) for t in body_toks)
            }
            group_lit_macros |= lit_macros
            file_data.append({
                "rel": rel,
                "toks": toks,
                "macros": macros,
                "callables": callables,
                "def_name_indices": def_name_indices,
            })

    group_tables = set()
    for fd in file_data:
        file_vars, file_tables = collect_literal_tables_and_vars(
            fd["toks"], 0, len(fd["toks"]), group_lit_macros
        )
        fd["file_vars"] = file_vars
        fd["file_tables"] = file_tables
        group_tables |= file_tables

    discovered, direct_init_types = discover_group_helpers(file_data)

    hits = []
    errors = []

    for h, overloads in discovered.items():
        override = helper_override.get(f"{h}@{group}", helper_override.get(h))
        if override not in CONCRETE_KINDS:
            continue
        kinds = {k for spec in overloads.values() for k in spec.values() if k != "enum_arg"}
        if len(kinds) == 1:
            dkind = next(iter(kinds))
            if dkind in CONCRETE_KINDS and dkind != override:
                errors.append(
                    f"helper kind mismatch for {h!r} in {group}: helpers.tsv says {override}, definition uses {dkind}"
                )

    # Pass 1: generic extraction of every game.* and core.* binding literal.
    for fd in file_data:
        rel = fd["rel"]
        streams = [(fd["toks"], False)] + [(m[2], True) for m in fd["macros"]]
        for toks, _ in streams:
            for i, (kind, val, line) in enumerate(toks):
                if kind != "str" or not is_binding_name(val):
                    continue
                where = f"{rel}:{line}"
                helper = enclosing_helper(toks, i)
                ekind = adjacent_enum_kind(toks, i)
                contexts = [(helper, ekind, ekind is not None and i > 0 and toks[i - 1][1] == "{")]
                var = named_literal_var(toks, i) if helper == "<init>" else None
                if var is not None:
                    uses = [j for j, t in enumerate(toks) if t[0] == "ident" and t[1] == var and j != i - 2]
                    if not uses:
                        errors.append(f"named binding constant {var!r} = {val!r} is never used at {where}")
                        continue
                    helpers = [enclosing_helper(toks, j) for j in uses]
                    known = [h for h in helpers if helper_kind_for(h, group, helper_override, discovered) is not None]
                    contexts = [(h, None, False) for h in (known or helpers[:1])]
                for helper, ekind, required_entry in contexts:
                    hkind = ekind if required_entry else helper_kind_for(helper, group, helper_override, discovered)
                    pkind = prefix_kind_of(val)

                    if hkind is None:
                        errors.append(f"unknown helper {helper!r} for {val!r} at {where}")
                        continue

                    if "%" in val:
                        if hkind != "expand":
                            errors.append(f"printf binding pattern {val!r} under non-expand helper {helper!r} at {where}")
                            continue
                        exp = expansions.get((group, val))
                        if exp is None:
                            errors.append(f"no expansion for printf binding pattern {val!r} at {where}")
                            continue
                        exp_kind, first, last = exp
                        if pkind is not None and exp_kind != pkind:
                            errors.append(
                                f"expansion kind {exp_kind} clashes with prefix kind {pkind} for {val!r} at {where}"
                            )
                            continue
                        for idx in range(first, last + 1):
                            hits.append((val.replace("%d", str(idx)), exp_kind, helper, where))
                        continue

                    if hkind == "expand":
                        errors.append(f"expand helper {helper!r} called with non-pattern {val!r} at {where}")
                        continue

                    concrete = set()
                    if pkind is not None:
                        concrete.add(pkind)
                    if ekind is not None:
                        concrete.add(ekind)
                    if hkind in CONCRETE_KINDS:
                        concrete.add(hkind)

                    if len(concrete) > 1:
                        errors.append(
                            f"kind mismatch for {val!r} at {where}: "
                            f"prefix={pkind}, helper={helper}({hkind}), enum={ekind}"
                        )
                        continue

                    if len(concrete) == 1:
                        hits.append((val, next(iter(concrete)), helper, where))
                    elif hkind == "any":
                        hits.append((val, "any", helper, where))
                    else:
                        errors.append(f"cannot determine binding kind for {val!r} under helper {helper!r} at {where}")

    # Pass 2: self-check every call to a seam or auto-discovered binding helper.
    for fd in file_data:
        rel = fd["rel"]
        file_vars = fd["file_vars"]
        fn_cache = {}

        def scope_info(c):
            key = id(c)
            if key not in fn_cache:
                btoks = c["toks"]
                bs, be = c["body_start"], c["body_end"]
                lvars, ltables = collect_literal_tables_and_vars(btoks, bs, be, group_lit_macros)
                all_tables = group_tables | ltables
                all_vars = file_vars | lvars
                params = {p for p in c["params"] if p}
                param_loops = find_loop_vars_over(btoks, bs, be, params)
                table_loops = find_loop_vars_over(btoks, bs, be, all_tables | all_vars)
                sbufs = collect_snprintf_buffers(btoks, bs, be, group, expansions)
                fn_cache[key] = (params, param_loops, all_vars, all_tables, table_loops, sbufs)
            return fn_cache[key]

        def check_stream(toks, def_set, fixed_callable):
            for i, (kind, val, line) in enumerate(toks):
                if kind != "ident" or val not in discovered:
                    continue
                where = f"{rel}:{line}"
                parsed = parse_call_at(toks, i, val, def_set, direct_init_types)
                if parsed is None:
                    continue
                if parsed[0] == "error":
                    errors.append(f"unparsable binding helper call at {where}: {parsed[1]}")
                    continue
                _, args, _, _ = parsed
                overloads = discovered[val]
                spec = overloads.get(len(args))
                if spec is None:
                    expected = "/".join(str(a) for a in sorted(overloads))
                    errors.append(
                        f"unparsable call to {val!r} at {where}: expected {expected} arguments, got {len(args)}"
                    )
                    continue
                c = fixed_callable if fixed_callable is not None else innermost_callable(fd["callables"], i)
                if val == "ol_cr_bindings_is_bound":
                    ks, ke = args[2]
                    if ks >= ke:
                        errors.append(f"unparsable call to {val!r} at {where}: empty kind argument")
                        continue
                    is_enum = ke == ks + 1 and toks[ks][0] == "ident" and toks[ks][1] in BIND_ENUM_KIND
                    if not is_enum:
                        ok_kind_arg = False
                        if c is not None:
                            params, param_loops, _, all_tables, table_loops, _ = scope_info(c)
                            if (ke == ks + 1 and toks[ks][0] == "ident" and toks[ks][1] in params) \
                                    or is_param_member_expr(toks, ks, ke, params, param_loops) \
                                    or is_param_member_expr(toks, ks, ke, all_tables, table_loops):
                                ok_kind_arg = True
                        if not ok_kind_arg:
                            errors.append(
                                f"unparsable kind argument {fmt_toks(toks, ks, ke)!r} in call to {val!r} at {where}"
                            )
                            continue
                for aidx, akind in spec.items():
                    as_, ae = args[aidx]
                    if as_ >= ae:
                        errors.append(f"unparsable call to {val!r} at {where}: empty binding-name argument")
                        continue
                    if ae == as_ + 1 and toks[as_][0] == "str":
                        lit = toks[as_][1]
                        if not is_valid_helper_literal(lit):
                            errors.append(
                                f"unparsable binding name literal {lit!r} passed to {val!r} at {where}"
                            )
                        elif is_binding_name(lit) and akind in CONCRETE_KINDS:
                            lpkind = prefix_kind_of(lit)
                            if lpkind is not None and lpkind != akind:
                                errors.append(
                                    f"kind mismatch for {lit!r} at {where}: "
                                    f"helper {val!r} arg #{aidx + 1} expects {akind}, got {lpkind}"
                                )
                        continue
                    tern = ternary_literals(toks, as_, ae)
                    if tern is not None:
                        bad = [s for s in tern if not is_valid_helper_literal(s)]
                        if bad:
                            errors.append(
                                f"unparsable binding name literal {bad[0]!r} passed to {val!r} at {where}"
                            )
                        continue

                    dynamic_out.append(f"{group}:{where}:{val}({fmt_toks(toks, as_, ae)})")

                    if c is None:
                        errors.append(
                            f"unparsable binding helper call {val}({fmt_toks(toks, as_, ae)}) at {where}: "
                            f"non-literal argument outside function scope"
                        )
                        continue

                    params, param_loops, all_vars, all_tables, table_loops, sbufs = scope_info(c)
                    if ae == as_ + 1 and toks[as_][0] == "ident" and toks[as_][1] in params:
                        continue
                    if is_param_member_expr(toks, as_, ae, params, param_loops):
                        continue
                    if ae == as_ + 1 and toks[as_][0] == "ident" and toks[as_][1] in all_vars:
                        continue
                    if is_param_member_expr(toks, as_, ae, all_tables, table_loops):
                        continue
                    if ae == as_ + 1 and toks[as_][0] == "ident" and toks[as_][1] in sbufs:
                        continue

                    errors.append(
                        f"unparsable binding helper call {val}({fmt_toks(toks, as_, ae)}) at {where}: "
                        f"argument is not a literal, constant table, wrapper parameter, or expanded snprintf buffer"
                    )

        check_stream(fd["toks"], fd["def_name_indices"], None)
        for c in fd["callables"]:
            if c["is_macro"]:
                check_stream(c["toks"], set(), c)

    return hits, errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True, help="compat/d2rcore/src of D2R-OpenLoader (read only)")
    ap.add_argument("--host-families", help="core/host/src/families of D2R-OpenLoader (read only), scanned as group host")
    ap.add_argument("--helpers", help="optional TSV helper -> kind overrides")
    ap.add_argument("--expansions", required=True, help="TSV of printf-built names")
    ap.add_argument("--built-names", help="TSV of host-family names built from a name array (tools/built_names.tsv)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--list-helpers", action="store_true")
    ap.add_argument("--list-dynamic", action="store_true", help="helper calls with non-literal name")
    args = ap.parse_args()

    src_root = pathlib.Path(args.src)
    helper_override = {}
    if args.helpers:
        for row in pathlib.Path(args.helpers).read_text().splitlines():
            if row and not row.startswith("#"):
                helper, kind = row.split("\t")[:2]
                helper_override[helper] = kind
    expansions = {}
    for row in pathlib.Path(args.expansions).read_text().splitlines():
        if row and not row.startswith("#"):
            g, pattern, kind, first, last = row.split("\t")[:5]
            expansions[(g, pattern)] = (kind, int(first), int(last))

    hits = {}
    errors = []
    dynamic = []
    for g in GROUPS:
        if g == "host":
            fam = pathlib.Path(args.host_families).resolve() if args.host_families else None
            if fam:
                if not fam.is_dir():
                    ghits, gerrs = [], [f"host families directory does not exist: {fam}"]
                else:
                    host_dirs = [fam]
                    host_inc = fam.parents[1] / "include"
                    if host_inc.is_dir():
                        host_dirs.append(host_inc)
                    ghits, gerrs = scan_group(fam.parents[3], g, helper_override, expansions, dynamic, host_dirs)
            else:
                ghits, gerrs = [], []
            if fam and fam.is_dir() and args.built_names:
                bhits, berrs = scan_built_names(fam, args.built_names)
                ghits = ghits + bhits
                gerrs = gerrs + berrs
        else:
            ghits, gerrs = scan_group(src_root, g, helper_override, expansions, dynamic)
        hits[g] = ghits
        errors.extend(gerrs)

    if args.list_dynamic:
        print("\n".join(dynamic))
        return 0

    if args.list_helpers:
        seen = {}
        for g, rows in hits.items():
            for name, kind, helper, where in rows:
                seen.setdefault(helper, []).append(f"{g}:{where}:{name}({kind})")
        for helper, refs in sorted(seen.items(), key=lambda kv: -len(kv[1])):
            first_group = refs[0].split(":", 1)[0]
            mark = helper_override.get(f"{helper}@{first_group}", helper_override.get(helper, "auto"))
            print(f"{mark}\t{helper}\t{len(refs)}\t{refs[0]}")
        return 0

    inventory = {}
    for g in GROUPS:
        for name, kind, helper, where in hits[g]:
            key = (g, name)
            prev = inventory.get(key)
            if prev is None:
                inventory[key] = [kind, helper, where]
            elif prev[0] == "any" and kind != "any":
                inventory[key] = [kind, helper, where]
            elif kind != "any" and kind != prev[0]:
                errors.append(f"kind clash for {name} in {g}: {prev[0]} at {prev[2]} vs {kind} at {where}")

    by_name = {}
    for (g, name), (kind, _, where) in inventory.items():
        if kind == "any":
            continue
        other = by_name.setdefault(name, (kind, g, where))
        if other[0] != kind:
            errors.append(f"cross-group kind clash for {name}: {other[0]} ({other[1]}) vs {kind} ({g})")

    for (g, name), (kind, helper, where) in inventory.items():
        if kind == "any" and name not in by_name:
            errors.append(f"unresolved kind for {name} in {g} via {helper} at {where}")

    for e in errors:
        print("error:", e, file=sys.stderr)
    if errors:
        return 1

    with open(args.out, "w", encoding="utf-8") as f:
        f.write("# group\tname\tkind\thelper\tfirst_ref\n")
        for (g, name), (kind, helper, where) in sorted(
                inventory.items(), key=lambda kv: (GROUPS.index(kv[0][0]), kv[0][1])):
            if kind == "any":
                kind = by_name[name][0]
            f.write(f"{g}\t{name}\t{kind}\t{helper}\t{where}\n")
    print(f"wrote {len(inventory)} group/name rows, {len({n for _, n in inventory})} distinct names")
    return 0


if __name__ == "__main__":
    sys.exit(main())
