# SPDX-License-Identifier: GPL-3.0-or-later
"""The convert rewrite pass: each conversion in a function of a floating value to an unsigned integer of the console's
32 bits, `unsigned int` or `unsigned long`, is wrapped in CodeWarrior's runtime conversion, `u32 n = f` made
`u32 n = __cvt_fp2unsigned(f)`, the call the console's compiler made for it. C and C++ leave a value below 0, or from
2^32 up, undefined, and a host gives its own: x86-64 gives 0 for -0.5 but a wrapped value for -1.5 or from 2^32 up,
where the console's runtime gives 0 below 0, and 0xFFFFFFFF from 2^32 up and for NaN. Each conversion costs one call,
as on the console. The unit that holds a wrapped conversion, or reads a header that does, includes the conversion's
declaration, `include`, first, before the line that keeps the original's line numbers.

A conversion of a constant, which the compiler folds, is left as it is, as the console's compiler folded it. A compound
assignment, `n += f`, converts its result, and where its target reads again with no effect, a variable or a member of
one, it is written out, `n = __cvt_fp2unsigned(n + (f))`. One a macro spells, any other compound assignment, one in an
override's or the port's text, and one in an initializer outside a function are listed: the pass does not wrap them,
and an override calls the conversion itself where its values can leave the type's range. Conversions to 8 and 16 bits
and to signed integers are left as they are: the console made those inline, by fctiwz to a signed 32-bit integer, as a
host does, but for a value out of that range, which fctiwz saturates and x86-64 gives as 0x80000000.

The proof: for each function of the units the port compiles, the conversions the walk found, those it wrapped and the
calls the text already makes by name, must be as many as the console's calls to the conversion in that function, which
the decompilation's split object of its unit holds (objdiff.json's target_path). A call to an inline function, or one
of internal linkage, that the object holds no copy of brings the callee's conversions with it, as the console's
compiler inlined them. A count that differs, and a function of the console that calls it and that no definition
matches, are the faults rewrite --faults fails on: a conversion the console's compiler folded or inlined, or one the
walk missed. `reviewed` names the functions whose count a review found gives the console's values, by the console's
calls, and an entry that matches no function whose count differs is stale, a fault as well, so that a review leaves
once its code changes. A function the port overrides is listed with its counts, for its override to call the
conversion where the console did.

The walk records each function's definition and each conversion and call in it, by the original files' offsets; the
solve makes the edits and the proof reads the console's objects.
"""

import functools
import os
import struct

from . import cwnames
from .decomp import Error
from .locate import _qualifiers, _scopes, _signature, _spaced

NAME = "convert"
VERSION = 1
# function: the conversion's name, which the console's code calls and the port's runtime defines. include: the header
# that declares it, which a unit holding a wrapped conversion includes first; "" when the port declares it otherwise.
# reviewed: '<file> <function> <calls>' of each function whose console's calls a review found the conversions found
# make, though their counts differ: the file from the decompilation's root, the function's symbol and its calls on the
# console, so that a change to either leaves the entry stale.
DEFAULTS = {"function": "__cvt_fp2unsigned", "include": "sonar/legacy/runtime.h", "reviewed": []}
SOLVE_KEYS = ("include", "reviewed")
CHECKED = ()
CHECK_FLAGS = []

# libclang's CXEvalResultKind of an integer and of a floating value.
_EVAL_CONSTANT = (1, 2)
# ELF: a symbol table and a relocation section with addends; a function's symbol; PowerPC's 24-bit relative branch.
_SHT_SYMTAB, _SHT_RELA = 2, 4
_STT_FUNC = 2
_R_PPC_REL24 = 10


def config(table):
    out = dict(DEFAULTS)
    out.update(table or {})
    for key in ("function", "include"):
        if not isinstance(out[key], str):
            raise Error(f"port.toml: rewrite.{NAME}.{key} must be a string")
    if not out["function"].isidentifier():
        raise Error(f"port.toml: rewrite.{NAME}.function must be a name")
    if not isinstance(out["reviewed"], list):
        raise Error(f"port.toml: rewrite.{NAME}.reviewed must be a list")
    for entry in out["reviewed"]:
        parts = entry.split() if isinstance(entry, str) else ()
        if len(parts) != 3 or not parts[2].isdigit():
            raise Error(f"port.toml: rewrite.{NAME}.reviewed entry {entry!r} is not '<file> <function> <calls>'")
    return out


class Walk:
    """The facts of a parse's conversions, into ctx's buckets by each declaration's file."""

    def __init__(self, ctx):
        self.ctx = ctx
        ci = ctx.ci
        self.ci = ci
        K = ci.CursorKind
        T = ci.TypeKind
        self.K = K
        self.targets = {T.UINT, T.ULONG}
        self.floats = {T.FLOAT, T.DOUBLE, T.LONGDOUBLE, T.HALF, T.FLOAT16}
        _, self.functions, self.named = _scopes(ci)
        self.records = {K.STRUCT_DECL, K.CLASS_DECL, K.UNION_DECL, K.CLASS_TEMPLATE,
                        K.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION}
        self.casts = {K.CSTYLE_CAST_EXPR, K.CXX_STATIC_CAST_EXPR, K.CXX_FUNCTIONAL_CAST_EXPR}
        self.function = ctx.config["function"]
        self.lib = ctx.lib
        self.facts = None
        # The place of the definition the walk is in, (original, offset); else why its conversions are listed.
        self.owner = None

    # places

    def at(self, location):
        ctx = self.ctx
        file, offset = ctx.file_location(location)
        if file is None:
            return None, 0, False
        spelled = ctx.spelling_location(location) == (file, offset)
        return ctx.name(file), offset, spelled

    def place(self, location):
        """(kind, original, offset) of a location, by where a macro is expanded; None in an overlay's line."""
        file, offset, _ = self.at(location)
        if file is None:
            return None
        return self.ctx.origin(file, offset)

    def span(self, cursor):
        """(original, begin, end) of a cursor's text where it is spelled in one of the decompilation's files; else
        why it is not."""
        a_file, a, a_ok = self.at(cursor.extent.start)
        b_file, b, b_ok = self.at(cursor.extent.end)
        if a_file is None or a_file != b_file or not (a_ok and b_ok) or b <= a:
            return "in a macro"
        first = self.ctx.origin(a_file, a)
        last = self.ctx.origin(b_file, b)
        if first is None or last is None or first[0] != "decomp":
            return "in an override's or the port's text"
        return first[1], first[2], last[2]

    # expressions

    def kind(self, e):
        return e.type.get_canonical().kind

    def operand(self, e):
        """A cast's operand, its last expression child; an implicit conversion's, its one child."""
        children = [child for child in e.get_children() if child.kind.is_expression()]
        if e.kind == self.K.UNEXPOSED_EXPR:
            return children[0] if len(children) == 1 else None
        return children[-1] if children else None

    def constant(self, e):
        """Whether the compiler folds an expression to a constant."""
        found = self.lib.clang_Cursor_Evaluate(e)
        if not found:
            return False
        kind = self.lib.clang_EvalResult_getKind(found)
        self.lib.clang_EvalResult_dispose(found)
        return kind in _EVAL_CONSTANT

    def record(self, e, operand, reason=None):
        where = self.place(e.extent.start)
        if where is None:
            return
        owner = self.owner
        if isinstance(owner, str):
            reason = reason or owner
            owner = None
        span = None if reason else self.span(operand)
        if isinstance(span, str):
            reason, span = span, None
        begin, end = (span[1], span[2]) if span else (None, None)
        if span and span[0] != where[1]:
            reason, begin, end = "in a macro", None, None
        self.facts.append(("CVT", where[1], where[2], begin, end, owner, reason))

    def conversion(self, e):
        if self.kind(e) not in self.targets:
            return
        operand = self.operand(e)
        if operand is None or self.kind(operand) not in self.floats or self.constant(operand):
            return
        self.record(e, operand)

    def plain(self, e):
        """Whether reading an lvalue again has no effect: a variable, a member of one or of this, an element at a
        constant or a variable's index, none volatile."""
        K = self.K
        if e.type.is_volatile_qualified():
            return False
        kind = e.kind
        children = [child for child in e.get_children() if child.kind.is_expression()]
        if kind == K.DECL_REF_EXPR:
            return e.referenced is not None and e.referenced.kind in (K.VAR_DECL, K.PARM_DECL)
        if kind == K.CXX_THIS_EXPR or kind == K.INTEGER_LITERAL:
            return True
        if kind in (K.MEMBER_REF_EXPR, K.PAREN_EXPR, K.UNEXPOSED_EXPR, K.ARRAY_SUBSCRIPT_EXPR):
            return len(children) <= 2 and all(self.plain(child) for child in children) and \
                (kind != K.MEMBER_REF_EXPR or len(children) == 1 or e.referenced is not None)
        return False

    def compound(self, e):
        """A compound assignment of a floating value to an unsigned integer, `n += f`: the console converts the result,
        `n = n + f`, which the pass writes out where n can be read again, `n = __cvt_fp2unsigned(n + (f))`."""
        children = [child for child in e.get_children() if child.kind.is_expression()]
        if len(children) != 2 or self.kind(children[0]) not in self.targets or self.kind(children[1]) not in self.floats:
            return
        target, value = children
        where = self.place(e.extent.start)
        left, right = self.span(target), self.span(value)
        if where is None or isinstance(self.owner, str) or isinstance(left, str) or isinstance(right, str) or \
                not left[0] == right[0] == where[1] or not self.plain(target):
            self.record(e, value, "in a compound assignment")
            return
        data = self.ctx.data(where[1])
        operator = data[left[2]:right[1]].strip()
        if operator not in (b"+=", b"-=", b"*=", b"/="):
            self.record(e, value, "in a compound assignment")
            return
        self.facts.append(("CMP", where[1], where[2], left[2], right[1], right[2], data[left[1]:left[2]],
                           operator[:1], self.owner))

    def call(self, e):
        """A call to the conversion by name; else, to a function the parse defines, which the console's compiler can
        have inlined, with its conversions."""
        callee = e.referenced
        if callee is None or isinstance(self.owner, str) or self.owner is None:
            return
        where = self.place(e.extent.start)
        if where is None:
            return
        if callee.spelling == self.function and callee.kind == self.K.FUNCTION_DECL:
            self.facts.append(("CALL", where[1], where[2], self.owner))
            return
        # Only an inline function or one of internal linkage, which the console's compiler can leave no copy of, and
        # never a virtual one, which a call through its table reaches.
        if callee.kind not in self.functions or (callee.kind == self.K.CXX_METHOD and callee.is_virtual_method()):
            return
        definition = callee.get_definition()
        if definition is None or not (definition.is_function_inlined() or
                                      definition.linkage == self.ci.LinkageKind.INTERNAL):
            return
        place = self.place(definition.location)
        if place is not None and place[0] == "decomp":
            self.facts.append(("USE", where[1], where[2], self.owner, (place[1], place[2])))

    # the walk

    def run(self, tu):
        self.top(tu.cursor)

    def top(self, cursor):
        K = self.K
        for child in cursor.get_children():
            if child.kind in (K.NAMESPACE, K.LINKAGE_SPEC, K.UNEXPOSED_DECL):
                self.top(child)
                continue
            file, _, _ = self.at(child.location)
            if file is None:
                continue
            facts = self.ctx.bucket(file)
            if facts is None:
                continue
            self.facts = facts
            self.owner = None
            self.declaration(child)

    def define(self, cursor):
        """The DEF fact of a function's definition; its place, or why its conversions are listed."""
        where = self.place(cursor.location)
        if where is None:
            return "in an overlay's line"
        kind, original, offset = where
        ci = self.ci
        base = cursor.spelling
        if not base.startswith("operator"):
            base = base.split("<", 1)[0]
        params = sum(1 for child in cursor.get_children() if child.kind == self.K.PARM_DECL)
        const = cursor.kind == self.K.CXX_METHOD and cursor.is_const_method()
        self.facts.append(("DEF", original, offset, kind, _qualifiers(ci, cursor, self.named), base, params, const,
                           _signature(ci, cursor)))
        return original, offset

    def declaration(self, cursor):
        K = self.K
        k = cursor.kind
        if k in self.functions:
            if cursor.is_definition():
                saved = self.owner
                self.owner = self.define(cursor)
                for child in cursor.get_children():
                    if child.kind == K.COMPOUND_STMT or (child.kind.is_expression() and k == K.CONSTRUCTOR):
                        self.visit(child)
                self.owner = saved
        elif k == K.VAR_DECL:
            # An initializer of static storage outside a function: its conversions are listed.
            saved = self.owner
            self.owner = "in an initializer outside a function"
            for child in cursor.get_children():
                if child.kind.is_expression():
                    self.visit(child)
            self.owner = saved
        elif k in self.records:
            for child in cursor.get_children():
                if child.kind in self.functions or child.kind in self.records or child.kind == K.VAR_DECL:
                    self.declaration(child)
        elif k in (K.NAMESPACE, K.LINKAGE_SPEC, K.UNEXPOSED_DECL):
            for child in cursor.get_children():
                self.declaration(child)

    def visit(self, cursor):
        K = self.K
        stack = [cursor]
        while stack:
            e = stack.pop()
            k = e.kind
            if k == K.LAMBDA_EXPR:
                continue
            if k in self.casts or k == K.UNEXPOSED_EXPR:
                self.conversion(e)
            elif k == K.COMPOUND_ASSIGNMENT_OPERATOR:
                self.compound(e)
            elif k == K.CALL_EXPR:
                self.call(e)
            stack.extend(reversed(list(e.get_children())))


# The solve


class Definition:
    def __init__(self, fact):
        _, self.file, self.offset, self.kind, qualifiers, self.base, self.params, self.const, self.signature = fact
        self.qualifiers = tuple(qualifiers)
        self.wrapped = 0
        self.called = 0
        self.listed = 0
        self.uses = []  # the places of the definitions each of its calls is to, a call each

    @property
    def found(self):
        return self.wrapped + self.called

    def counts(self, inlined=0):
        out = f"{self.wrapped} wrapped, {self.called} called by name"
        out += f", {self.listed} listed" if self.listed else ""
        return out + (f", {inlined} in functions inlined" if inlined else "")


class Result:
    SECTIONS = (("left", "conversions left as they are"),
                ("unproven", "functions whose conversions found are not the console's calls"),
                ("unmatched", "functions of the console that call the conversion and match no definition"),
                ("reviewed", "such functions [rewrite.convert] reviewed names, whose console's calls a review found "
                             "the conversions found make"),
                ("stale", "[rewrite.convert] reviewed entries that match no function whose count differs, by its name "
                          "and the console's calls"),
                ("overridden", "functions the port overrides, by the console's calls and the override's"),
                ("absent", "functions with conversions found that no function of the console matches, nor holds "
                           "inlined"))
    # What sl_port.py rewrite --faults fails on: a count the console's code does not prove, and a review gone stale.
    FAULTS = ("unproven", "unmatched", "stale")

    def __init__(self):
        self.edits = {}
        self.counts = {}
        self.includes = []  # the headers a unit holding an edit includes first
        self.left = []  # (file, offset, reason)
        self.unproven = []  # (file, offset, function, counts)
        self.unmatched = []  # (file, offset, function, calls)
        self.reviewed = []  # (file, offset, function, counts, its entry)
        self.stale = []  # (None, 0, the entry)
        self.overridden = []  # (file, offset, function, counts)
        self.absent = []  # (file, offset, function, counts)
        self.definitions = {}  # (file, offset): Definition
        self.reads = []  # the console's objects the proof read, which the step's depfile lists


def solve(facts, conf):
    definitions = {}
    sites = {}
    calls = set()
    uses = set()
    compounds = set()
    for fact in facts:
        if fact[0] == "DEF":
            definitions.setdefault((fact[1], fact[2]), Definition(fact))
        elif fact[0] == "CVT":
            sites.setdefault((fact[1], fact[2], fact[3], fact[4], fact[6]), fact)
        elif fact[0] == "CALL":
            calls.add(fact[1:])
        elif fact[0] == "USE":
            uses.add(fact[1:])
        elif fact[0] == "CMP":
            compounds.add(fact[1:])
    result = Result()
    opens = {}
    closes = {}
    for key in sorted(sites, key=lambda k: (k[0], k[1], k[2] or 0, k[3] or 0, k[4] or "")):
        _, file, offset, begin, end, owner, reason = sites[key]
        definition = definitions.get(owner) if owner else None
        if reason:
            result.left.append((file, offset, reason))
            if definition:
                definition.listed += 1
            continue
        opens[(file, begin)] = opens.get((file, begin), 0) + 1
        closes[(file, end)] = closes.get((file, end), 0) + 1
        if definition:
            definition.wrapped += 1
    for _, _, owner in calls:
        definition = definitions.get(owner) if owner else None
        if definition:
            definition.called += 1
    for _, _, owner, callee in sorted(uses):
        definition = definitions.get(owner)
        if definition and callee in definitions and callee != owner:
            definition.uses.append(callee)
    replaced = []
    for file, offset, end_of_target, start_of_value, end, target, operator, owner in sorted(compounds):
        # n += f, from the end of n to the start of f: ' = __cvt_fp2unsigned(n + (', and '))' after f.
        text = b" = " + conf["function"].encode() + b"(" + target + b" " + operator + b" ("
        replaced.append((file, end_of_target, start_of_value, text))
        closes[(file, end)] = closes.get((file, end), 0) + 2
        definition = definitions.get(owner)
        if definition:
            definition.wrapped += 1
    for file, begin, end, text in replaced:
        result.edits.setdefault(file, []).append((begin, end, text))
    opener = f"{conf['function']}(".encode()
    for file, at in sorted(set(opens) | set(closes)):
        # Where one operand ends and another begins, the first closes before the second opens.
        text = b")" * closes.get((file, at), 0) + opener * opens.get((file, at), 0)
        result.edits.setdefault(file, []).append((at, at, text))
    wrapped = sum(opens.values()) + len(compounds)
    if wrapped:
        result.counts["conversions wrapped"] = wrapped
        if conf["include"]:
            result.includes = [conf["include"]]
    if compounds:
        result.counts["compound assignments written out"] = len(compounds)
    if calls:
        result.counts["conversions called by name"] = len(calls)
    result.definitions = definitions
    return result


# The proof


def function_calls(path):
    """{function's symbol: {symbol: its calls to it}} of a big-endian 32-bit PowerPC ELF object, every function's:
    the R_PPC_REL24 relocations, a call each, in each function's bytes."""
    try:
        with open(path, "rb") as file:
            data = file.read()
    except OSError as error:
        raise Error(f"cannot read the console's object {path}: {error}")
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 2:
        raise Error(f"{path} is not a big-endian 32-bit ELF object")
    try:
        shoff, = struct.unpack_from(">I", data, 0x20)
        shentsize, shnum = struct.unpack_from(">HH", data, 0x2E)
        sections = [struct.unpack_from(">10I", data, shoff + index * shentsize) for index in range(shnum)]
        tables = [index for index, s in enumerate(sections) if s[1] == _SHT_SYMTAB]
        if not tables:
            return {}
        table = sections[tables[0]]
        strings = sections[table[6]]

        def text(offset):
            start = strings[4] + offset
            return data[start:data.index(b"\0", start)].decode("latin-1")

        symbols = [struct.unpack_from(">IIIBBH", data, table[4] + index * 16) for index in range(table[5] // 16)]
        names = [text(symbol[0]) for symbol in symbols]
        starts = {}  # section: [(address, size, name)]
        out = {}
        for name, (_, value, size, info, _, section) in zip(names, symbols):
            if info & 0xF == _STT_FUNC and name:
                starts.setdefault(section, []).append((value, size, name))
                out.setdefault(name, {})
        for section in sections:
            if section[1] != _SHT_RELA or section[6] != tables[0] or section[9] != 12:
                continue
            within = starts.get(section[7], [])
            for index in range(section[5] // 12):
                at, info, _ = struct.unpack_from(">IIi", data, section[4] + index * 12)
                if info & 0xFF != _R_PPC_REL24:
                    continue
                owner = next((name for value, size, name in within if value <= at < value + size), None)
                if owner is not None:
                    target = names[info >> 8]
                    out[owner][target] = out[owner].get(target, 0) + 1
        return out
    except (struct.error, IndexError, ValueError):
        raise Error(f"{path}: its ELF sections cannot be read") from None


def _match(name, candidates, source, sources):
    """The definitions a console function's name is: by the unit's own source first, then outside every unit's."""
    found = [d for d in candidates if name.params is None or d.params == name.params]
    own = [d for d in found if d.file == source]
    found = own or [d for d in found if d.file not in sources]
    if len(found) > 1 and name.signature is not None:
        found = [d for d in found if d.signature == name.signature] or found
    if len(found) > 1 and name.const:
        found = [d for d in found if d.const] or found
    return found


def _named(name, definition):
    return (tuple(name.qualifiers) == definition.qualifiers and _spaced(name.base) == _spaced(definition.base) and
            (name.params is None or name.params == definition.params))


def _inlined(definition, targets, present, definitions, held, depth=0):
    """The conversions of the inline functions a definition calls that the console's function, by the names it calls,
    targets, does not call, and its object holds no copy of, as its names present say: the console's compiler inlined
    them, and their conversions are its own. held gets each such definition."""
    total = 0
    for place in definition.uses:
        callee = definitions[place]
        if depth > 8 or any(_named(name, callee) for name in targets) or \
                any(_named(name, callee) for name in present.get((callee.qualifiers, _spaced(callee.base)), ())):
            continue
        own = callee.found + callee.listed + _inlined(callee, targets, present, definitions, held, depth + 1)
        if own:
            held.add(place)
        total += own
    return total


def prove(result, port, conf, units):
    """Checks each compiled unit's functions against the console's object of the unit: the units, decomp.Units."""
    decomp = port.decomp
    function = conf["function"]
    definitions = result.definitions
    by_name = {}
    for definition in definitions.values():
        by_name.setdefault((definition.qualifiers, _spaced(definition.base)), []).append(definition)
    reviewed = {}
    for entry in conf["reviewed"]:
        file, symbol, calls = entry.split()
        reviewed[(decomp.path(file), symbol)] = (int(calls), entry)
    named = set()
    read = functools.lru_cache(maxsize=None)(cwnames.parse)
    sources = {decomp.path(unit.source) for unit in units}
    matched = set()
    held = set()
    proven = 0
    missing = []
    for unit in units:
        if not unit.target:
            continue
        path = os.path.join(decomp.root, unit.target)
        if not os.path.exists(path):
            missing.append(unit.target)
            continue
        result.reads.append(path)
        source = decomp.path(unit.source)
        console = function_calls(path)
        present = {}
        for symbol in console:
            name = read(symbol)
            present.setdefault((tuple(name.qualifiers), _spaced(name.base)), []).append(name)
        for symbol in sorted(console):
            calls = console[symbol].get(function, 0)
            name = read(symbol)
            candidates = by_name.get((tuple(name.qualifiers), _spaced(name.base)), ())
            found = _match(name, candidates, source, sources) if candidates else []
            if len(found) != 1:
                if calls:
                    why = "no definition" if not found else \
                        f"{len(found)} definitions, " + ", ".join(decomp.relative(d.file) for d in found)
                    result.unmatched.append((source, 0, symbol, f"the console's {calls}; {why}"))
                continue
            definition = found[0]
            matched.add((definition.file, definition.offset))
            targets = [read(target) for target in console[symbol] if target != function]
            inside = set()
            inlined = _inlined(definition, targets, present, definitions, inside)
            have = definition.found + definition.listed + inlined
            if not calls and not have:
                continue
            counts = f"the console's {calls}, {definition.counts(inlined)}"
            if definition.kind != "decomp":
                result.overridden.append((definition.file, definition.offset, symbol, counts))
                continue
            key = (definition.file, symbol)
            if have == calls:
                proven += 1
                held |= inside
            elif key in reviewed and reviewed[key][0] == calls and have:
                named.add(key)
                result.reviewed.append((definition.file, definition.offset, symbol, counts, reviewed[key][1]))
            else:
                result.unproven.append((definition.file, definition.offset, symbol, counts))
    if missing:
        raise Error(f"the console's objects of {len(missing)} units are missing, {missing[0]} first; the "
                    f"decompilation's configure writes them")
    for key in sorted(set(reviewed) - named):
        result.stale.append((None, 0, reviewed[key][1]))
    for place, definition in definitions.items():
        if definition.found and place not in matched and place not in held and definition.kind == "decomp":
            name = "::".join(definition.qualifiers + (definition.base,))
            result.absent.append((definition.file, definition.offset, name, definition.counts()))
    result.counts["functions proven"] = proven
