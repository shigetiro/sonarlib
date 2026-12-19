# SPDX-License-Identifier: GPL-3.0-or-later
"""The convert rewrite pass: each conversion in a function of a floating value to an integer is made as the console's
code made it, of two kinds. One to an unsigned integer of the console's 32 bits, `unsigned int` or `unsigned long`, is
wrapped in CodeWarrior's runtime conversion, `u32 n = f` made `u32 n = __cvt_fp2unsigned(f)`, the call the console's
compiler made for it. One to a signed integer of 32 bits or fewer, `long` as the console's 32, or to an unsigned one of
8 or 16 bits, which the console's compiler made inline by fctiwz to a signed 32-bit integer and kept the low bits of,
is wrapped in a function that gives fctiwz's integer, `s16 n = f` made `s16 n = sl_fp_fctiwz_i32(f)`, and the integer
converts to the type as the console's store kept its low bits. C and C++ leave a value out of the type's range
undefined, and a host gives its own: x86-64 gives 0 for -0.5 to unsigned but a wrapped value for -1.5 or from 2^32 up,
where the console's runtime gives 0 below 0, and 0xFFFFFFFF from 2^32 up and for NaN; and x86-64 gives 0x80000000 for
a value out of a signed 32 bits, where fctiwz saturates, while ARM saturates at an unsigned narrow type. Each
conversion to unsigned costs one call, as on the console, and each by fctiwz a comparison or two. Each file that holds
a wrapped conversion includes the declarations of the kinds it holds, `include` and `fctiwz_include`, and each unit
that reads such a header includes the header's too, first, before the line that keeps the original's line numbers; a
unit that converts only by fctiwz so never reads the runtime's declarations, which a game's own may differ from. bool
and 64-bit integers are left as they are: one is a comparison, and the console's runtime converts the other by other
functions.

A conversion of a constant, which the compiler folds, is left as it is, as the console's compiler folded it. The
elements of a braced initializer convert to their fields' or elements' types, which libclang shows in C++ without
their implicit casts: the walk follows a record's bases and fields, a union's first and an array's elements, and stops
where braces are elided, an element is designated or a record has an anonymous member, which the proof then finds. A
conversion a macro's argument spells is edited in the argument's text, and where the macro expands its argument more
than once, as ABS(x) does, each expansion is a conversion the proof counts. A compound assignment, `n += f`, converts
its result, and where its target reads again with no effect, a variable or a member of one, it is written out,
`n = __cvt_fp2unsigned(n + (f))`. One a macro's body spells, any other compound assignment, one in the port's text
that is not an override's, and one in an initializer outside a function are listed: the pass does not wrap them.

An override's conversions are wrapped as the decompilation's are. The override's file stays as its author wrote it:
the edits are made in a copy of it the tree holds, which the overlay of the original's file includes in the override's
place (overlay.py), and each unit that reads the copy includes the conversions' headers first.

The proof: for each function of the units the port compiles, the conversions of each kind the walk found, those it
wrapped and the calls the text already makes by name, must be as many as the console's function makes, which the
decompilation's split object of its unit holds (objdiff.json's target_path): its calls to the runtime's conversion, and
its fctiwz instructions. A function matches its console's symbol by CodeWarrior's mangling, a game's s32 and u32 as the
console's long, `l` and `Ul`, where sonar/legacy/types.h declares them, and a name a macro gives, as sonar/legacy/libm.h
names MSL's functions, as written. A call to an inline function, or one of internal linkage, that the object holds no
copy of brings the callee's conversions with it, as the console's compiler inlined them. A count that differs, and a
function of the console that converts and that no definition matches, are the faults rewrite --faults fails on: a
conversion the console's compiler folded or inlined, or one the walk missed. `reviewed` and `fctiwz_reviewed` name the
functions whose count a review found gives the console's values, by the console's count, and an entry that matches no
function whose count differs is stale, a fault as well, so that a review leaves once its code changes. A function the
port overrides is listed with its counts, the console's and the override's, which need not agree: an override is the
port's own code.

The walk records each function's definition and each conversion and call in it, by the original files' offsets; the
solve makes the edits and the proof reads the console's objects.
"""

import functools
import os
import re
import struct

from . import cwnames
from .decomp import Error
from .locate import _qualifiers, _scopes, _signature, _spaced

NAME = "convert"
VERSION = 4
# function: the conversion to unsigned's name, which the console's code calls and the port's runtime defines; "" leaves
# those conversions as they are. include: the header that declares it, which a unit holding a wrapped conversion
# includes first; "" when the port declares it otherwise. reviewed: '<file> <function> <calls>' of each function whose
# console's calls a review found the conversions found make, though their counts differ: the file from the
# decompilation's root, the function's symbol and its calls on the console, so that a change to either leaves the
# entry stale. fctiwz_function, fctiwz_include and fctiwz_reviewed: the same of the conversions the console made inline
# by fctiwz, the function that gives fctiwz's integer, its header, and the reviews by the console's fctiwz count.
DEFAULTS = {"function": "__cvt_fp2unsigned", "include": "sonar/legacy/runtime.h", "reviewed": [],
            "fctiwz_function": "sl_fp_fctiwz_i32", "fctiwz_include": "sonar/legacy/fp.h", "fctiwz_reviewed": []}
SOLVE_KEYS = ("include", "reviewed", "fctiwz_include", "fctiwz_reviewed")
# The two kinds of conversion, by how the console's code made them: a call to its runtime, and fctiwz inline. Each
# kind's keys: its function's, its include's and its reviews'.
CALL, FCTIWZ = "call", "fctiwz"
KINDS = {CALL: ("function", "include", "reviewed"), FCTIWZ: ("fctiwz_function", "fctiwz_include", "fctiwz_reviewed")}
CHECKED = ()
CHECK_FLAGS = []

# libclang's CXEvalResultKind of an integer and of a floating value.
_EVAL_CONSTANT = (1, 2)
# ELF: a section of the program's bytes, a symbol table and a relocation section with addends; a function's symbol;
# PowerPC's 24-bit relative branch.
_SHT_PROGBITS, _SHT_SYMTAB, _SHT_RELA = 1, 2, 4
_STT_FUNC = 2
_R_PPC_REL24 = 10
# PowerPC's fctiwz, its primary and extended opcodes: 63 and 15, the record bit either.
_FCTIWZ = (63, 15)
_DECLARATOR = re.compile(rb"([A-Za-z_][A-Za-z0-9_]*)\s*\(")


def config(table):
    out = dict(DEFAULTS)
    out.update(table or {})
    for function, include, reviewed in KINDS.values():
        for key in (function, include):
            if not isinstance(out[key], str):
                raise Error(f"port.toml: rewrite.{NAME}.{key} must be a string")
        if out[function] and not out[function].isidentifier():
            raise Error(f"port.toml: rewrite.{NAME}.{function} must be a name")
        if not isinstance(out[reviewed], list):
            raise Error(f"port.toml: rewrite.{NAME}.{reviewed} must be a list")
        count = "<calls>" if reviewed == "reviewed" else "<fctiwz>"
        for entry in out[reviewed]:
            parts = entry.split() if isinstance(entry, str) else ()
            if len(parts) != 3 or not parts[2].isdigit():
                raise Error(f"port.toml: rewrite.{NAME}.{reviewed} entry {entry!r} is not '<file> <function> {count}'")
    if out["function"] and out["function"] == out["fctiwz_function"]:
        raise Error(f"port.toml: rewrite.{NAME}.function and fctiwz_function must differ")
    return out


def label(conf, kind):
    """A kind's name in the report: the console's runtime function, or fctiwz."""
    return conf["function"] if kind == CALL else "fctiwz"


class Walk:
    """The facts of a parse's conversions, into ctx's buckets by each declaration's file."""

    def __init__(self, ctx):
        self.ctx = ctx
        ci = ctx.ci
        self.ci = ci
        K = ci.CursorKind
        T = ci.TypeKind
        self.K = K
        conf = ctx.config
        # The integer types a conversion of a floating value to is wrapped, by kind: unsigned of the console's 32 bits;
        # signed of 32 bits or fewer, long as the console's 32, and unsigned of 8 or 16 bits. Not bool, which is a
        # comparison, nor 64 bits, which the console's runtime converts by other functions.
        self.targets = {}
        if conf["function"]:
            self.targets.update(dict.fromkeys((T.UINT, T.ULONG), CALL))
        if conf["fctiwz_function"]:
            self.targets.update(dict.fromkeys((T.CHAR_S, T.SCHAR, T.SHORT, T.INT, T.LONG, T.CHAR_U, T.UCHAR,
                                               T.USHORT), FCTIWZ))
        self.names = {conf[KINDS[kind][0]]: kind for kind in KINDS if conf[KINDS[kind][0]]}
        self.floats = {t for t in (T.FLOAT, T.DOUBLE, T.LONGDOUBLE, T.HALF, getattr(T, "FLOAT16", None)) if t is not None}
        _, self.functions, self.named = _scopes(ci)
        self.records = {K.STRUCT_DECL, K.CLASS_DECL, K.UNION_DECL, K.CLASS_TEMPLATE,
                        K.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION}
        self.casts = {K.CSTYLE_CAST_EXPR, K.CXX_STATIC_CAST_EXPR, K.CXX_FUNCTIONAL_CAST_EXPR}
        self.lib = ctx.lib
        self.facts = None
        # The place of the definition the walk is in, (original, offset); else why its conversions are listed.
        self.owner = None
        self.repeats = {}  # (the facts' list, a conversion's place): the facts made there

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
        """(original, begin, end) of a cursor's text where it is spelled in one of the decompilation's files or of
        the port's overrides; else why it is not."""
        a_file, a, a_ok = self.at(cursor.extent.start)
        b_file, b, b_ok = self.at(cursor.extent.end)
        if a_file is None or a_file != b_file or not (a_ok and b_ok) or b <= a:
            return "in a macro"
        first = self.ctx.origin(a_file, a)
        last = self.ctx.origin(b_file, b)
        if first is None or last is None or (first[0] != "decomp" and not self.ctx.override(first[1])):
            return "in the port's text"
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

    def record(self, e, operand, kind, reason=None):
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
        # A macro that expands its argument more than once, as ABS(x) does, makes as many conversions of its text:
        # each fact is numbered among those of its place in the walk, so the solve counts each and edits once.
        place = (id(self.facts), where[1], where[2], begin, end, reason, kind)
        nth = self.repeats.get(place, 0)
        self.repeats[place] = nth + 1
        self.facts.append(("CVT", where[1], where[2], begin, end, owner, reason, kind, nth))

    def conversion(self, e):
        kind = self.targets.get(self.kind(e))
        if kind is None:
            return
        operand = self.operand(e)
        if operand is None or self.kind(operand) not in self.floats or self.constant(operand):
            return
        self.record(e, operand, kind)

    def initializer(self, e):
        """The conversions of a braced initializer's elements, which libclang shows in C++ without their implicit
        casts: each element of a floating type whose field or element is an integer the pass converts to. An element
        that is itself in braces is its own list's."""
        for element, target in self.elements(e):
            kind = self.targets.get(target.get_canonical().kind)
            if kind is not None and self.kind(element) in self.floats and not self.constant(element):
                self.record(element, element, kind)

    def elements(self, e):
        """Each element of a braced initializer, by the type it initializes: a record's bases and fields in order, a
        union's first, an array's element type, a scalar's own. Where braces are elided, an element is designated or
        a record has an anonymous member, the places stop being followed; the proof finds what that leaves."""
        K, T = self.K, self.ci.TypeKind
        type = e.type.get_canonical()
        element = None
        if type.kind in (T.CONSTANTARRAY, T.INCOMPLETEARRAY):
            element, targets = type.get_array_element_type(), None
        elif type.kind == T.RECORD:
            declaration = type.get_declaration()
            targets = []
            for child in declaration.get_children():
                if child.kind == K.CXX_BASE_SPECIFIER:
                    targets.append(child.type)
                elif child.kind == K.FIELD_DECL and (child.spelling or not child.is_bitfield()):
                    targets.append(child.type)
                elif child.kind in (K.STRUCT_DECL, K.UNION_DECL) and child.is_anonymous() and \
                        getattr(child, "is_anonymous_record_decl", lambda: True)():
                    return
            if declaration.kind == K.UNION_DECL:
                targets = targets[:1]
        else:
            targets = [type]
        aggregates = (T.RECORD, T.CONSTANTARRAY, T.INCOMPLETEARRAY)
        for i, child in enumerate(c for c in e.get_children() if c.kind.is_expression()):
            target = element if targets is None else targets[i] if i < len(targets) else None
            if target is None or child.type.get_canonical().kind == T.VOID:
                return
            if child.kind == K.INIT_LIST_EXPR:
                continue
            if target.get_canonical().kind in aggregates and child.type.get_canonical() != target.get_canonical():
                return
            yield child, target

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
        """A compound assignment of a floating value to an integer the pass converts, `n += f`: the console converts
        the result, `n = n + f`, which the pass writes out where n can be read again, as
        `n = __cvt_fp2unsigned(n + (f))`."""
        children = [child for child in e.get_children() if child.kind.is_expression()]
        if len(children) != 2 or self.kind(children[1]) not in self.floats:
            return
        target, value = children
        kind = self.targets.get(self.kind(target))
        if kind is None:
            return
        where = self.place(e.extent.start)
        left, right = self.span(target), self.span(value)
        if where is None or isinstance(self.owner, str) or isinstance(left, str) or isinstance(right, str) or \
                not left[0] == right[0] == where[1] or not self.plain(target):
            self.record(e, value, kind, "in a compound assignment")
            return
        data = self.ctx.data(where[1])
        operator = data[left[2]:right[1]].strip()
        if operator not in (b"+=", b"-=", b"*=", b"/="):
            self.record(e, value, kind, "in a compound assignment")
            return
        self.facts.append(("CMP", where[1], where[2], left[2], right[1], right[2], data[left[1]:left[2]],
                           operator[:1], self.owner, kind))

    def call(self, e):
        """A call to a conversion by name; else, to a function the parse defines, which the console's compiler can
        have inlined, with its conversions."""
        callee = e.referenced
        if callee is None or isinstance(self.owner, str) or self.owner is None:
            return
        where = self.place(e.extent.start)
        if where is None:
            return
        if callee.spelling in self.names and callee.kind == self.K.FUNCTION_DECL:
            self.facts.append(("CALL", where[1], where[2], self.owner, self.names[callee.spelling]))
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
        file, at, spelled = self.at(cursor.location)
        if not spelled and file is not None:
            # A name a macro gives, as sonar/legacy/libm.h names MSL's functions sl_legacy_ and theirs: the console's
            # compiler saw the name written there, the one its symbol bears, when the declarator's ( follows it.
            written = _DECLARATOR.match(self.ctx.data(file), at)
            if written:
                base = written.group(1).decode()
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
            elif k == K.INIT_LIST_EXPR:
                self.initializer(e)
            stack.extend(reversed(list(e.get_children())))


# The solve


class Definition:
    def __init__(self, fact):
        _, self.file, self.offset, self.kind, qualifiers, self.base, self.params, self.const, self.signature = fact
        self.qualifiers = tuple(qualifiers)
        # Its conversions of each kind: those wrapped, those called by name and those listed.
        self.wrapped = dict.fromkeys(KINDS, 0)
        self.called = dict.fromkeys(KINDS, 0)
        self.listed = dict.fromkeys(KINDS, 0)
        self.uses = []  # the places of the definitions each of its calls is to, a call each

    def found(self, kind):
        return self.wrapped[kind] + self.called[kind]

    def counts(self, kind, inlined=0):
        out = f"{self.wrapped[kind]} wrapped, {self.called[kind]} called by name"
        out += f", {self.listed[kind]} listed" if self.listed[kind] else ""
        return out + (f", {inlined} in functions inlined" if inlined else "")


class Result:
    # Each entry after a function's place names the kind, by the console's runtime function or fctiwz.
    SECTIONS = (("left", "conversions left as they are"),
                ("unproven", "functions whose conversions found are not the console's"),
                ("unmatched", "functions of the console that convert and match no definition"),
                ("reviewed", "such functions [rewrite.convert] reviewed or fctiwz_reviewed names, whose console's "
                             "count a review found the conversions found make"),
                ("stale", "[rewrite.convert] reviewed and fctiwz_reviewed entries that match no function whose count "
                          "differs, by its name and the console's count"),
                ("overridden", "functions the port overrides, by the console's count and the override's"),
                ("absent", "functions with conversions found that no function of the console matches, nor holds "
                           "inlined"))
    # What sl_port.py rewrite --faults fails on: a count the console's code does not prove, and a review gone stale.
    FAULTS = ("unproven", "unmatched", "stale")

    def __init__(self):
        self.edits = {}
        self.counts = {}
        self.includes = {}  # {file holding an edit: the headers it and each unit that reads it include first}
        self.left = []  # (file, offset, kind, reason)
        self.unproven = []  # (file, offset, function, kind, counts)
        self.unmatched = []  # (file, offset, function, kind, count)
        self.reviewed = []  # (file, offset, function, kind, counts, its entry)
        self.stale = []  # (None, 0, the key, the entry)
        self.overridden = []  # (file, offset, function, kind, counts)
        self.absent = []  # (file, offset, function, kind, counts)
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
            # A header's facts can come from more than one walk of it, each with the same numbers.
            sites.setdefault((fact[1], fact[2], fact[3], fact[4], fact[6]), [fact, set()])[1].add(fact[8])
        elif fact[0] == "CALL":
            calls.add(fact[1:])
        elif fact[0] == "USE":
            uses.add(fact[1:])
        elif fact[0] == "CMP":
            compounds.add(fact[1:])
    result = Result()
    names = {kind: conf[keys[0]] for kind, keys in KINDS.items()}
    wrapped = dict.fromkeys(KINDS, 0)
    opens = {}  # (file, offset): [(the operand's end, kind)]
    closes = {}
    kinds_of = {}  # file: the kinds it holds a wrapped conversion of
    for key in sorted(sites, key=lambda k: (k[0], k[1], k[2] or 0, k[3] or 0, k[4] or "")):
        (_, file, offset, begin, end, owner, reason, kind, _), times = sites[key]
        times = len(times)
        definition = definitions.get(owner) if owner else None
        if reason:
            result.left.append((file, offset, label(conf, kind), reason))
            if definition:
                definition.listed[kind] += times
            continue
        opens.setdefault((file, begin), []).append((end, kind))
        closes[(file, end)] = closes.get((file, end), 0) + 1
        kinds_of.setdefault(file, set()).add(kind)
        wrapped[kind] += 1
        if definition:
            definition.wrapped[kind] += times
    called = dict.fromkeys(KINDS, 0)
    for _, _, owner, kind in calls:
        called[kind] += 1
        definition = definitions.get(owner) if owner else None
        if definition:
            definition.called[kind] += 1
    for _, _, owner, callee in sorted(uses):
        definition = definitions.get(owner)
        if definition and callee in definitions and callee != owner:
            definition.uses.append(callee)
    replaced = []
    written = dict.fromkeys(KINDS, 0)
    for file, offset, end_of_target, start_of_value, end, target, operator, owner, kind in sorted(compounds):
        # n += f, from the end of n to the start of f: ' = __cvt_fp2unsigned(n + (', and '))' after f.
        text = b" = " + names[kind].encode() + b"(" + target + b" " + operator + b" ("
        replaced.append((file, end_of_target, start_of_value, text))
        closes[(file, end)] = closes.get((file, end), 0) + 2
        kinds_of.setdefault(file, set()).add(kind)
        written[kind] += 1
        definition = definitions.get(owner)
        if definition:
            definition.wrapped[kind] += 1
    for file, begin, end, text in replaced:
        result.edits.setdefault(file, []).append((begin, end, text))
    for file, at in sorted(set(opens) | set(closes)):
        # Where one operand ends and another begins, the first closes before the second opens; operands that begin
        # at one place open from the outermost, the one that ends last.
        inner = sorted(opens.get((file, at), ()), key=lambda entry: -entry[0])
        text = b")" * closes.get((file, at), 0) + b"".join(names[kind].encode() + b"(" for _, kind in inner)
        result.edits.setdefault(file, []).append((at, at, text))
    for file, kinds in kinds_of.items():
        # Each file includes the headers of the kinds it holds, so a unit that converts only by fctiwz never reads
        # the runtime's declarations, which a game's own may differ from.
        headers = [conf[KINDS[kind][1]] for kind in KINDS if kind in kinds and conf[KINDS[kind][1]]]
        if headers:
            result.includes[file] = headers
    for kind in KINDS:
        name = label(conf, kind)
        if wrapped[kind] + written[kind]:
            result.counts[f"{name}: conversions wrapped"] = wrapped[kind] + written[kind]
        if written[kind]:
            result.counts[f"{name}: compound assignments written out"] = written[kind]
        if called[kind]:
            result.counts[f"{name}: conversions called by name"] = called[kind]
    result.definitions = definitions
    return result


# The proof


def function_code(path):
    """{function's symbol: ({symbol: its calls to it}, its fctiwz instructions)} of a big-endian 32-bit PowerPC ELF
    object, every function's: the R_PPC_REL24 relocations, a call each, and the fctiwz words in each function's
    bytes."""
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
                words = 0
                if 0 < section < len(sections) and sections[section][1] == _SHT_PROGBITS:
                    at = sections[section][4] + value
                    for word, in struct.iter_unpack(">I", data[at:at + (size & ~3)]):
                        words += (word >> 26, (word >> 1) & 0x3FF) == _FCTIWZ
                calls, before = out.setdefault(name, ({}, 0))
                out[name] = (calls, before + words)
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
                    out[owner][0][target] = out[owner][0].get(target, 0) + 1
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


def _inlined(definition, kind, targets, present, definitions, held, depth=0):
    """The conversions of a kind of the inline functions a definition calls that the console's function, by the names
    it calls, targets, does not call, and its object holds no copy of, as its names present say: the console's compiler
    inlined them, and their conversions are its own. held gets each such definition."""
    total = 0
    for place in definition.uses:
        callee = definitions[place]
        if depth > 8 or any(_named(name, callee) for name in targets) or \
                any(_named(name, callee) for name in present.get((callee.qualifiers, _spaced(callee.base)), ())):
            continue
        own = callee.found(kind) + callee.listed[kind] + _inlined(callee, kind, targets, present, definitions, held,
                                                                  depth + 1)
        if own:
            held.add(place)
        total += own
    return total


def prove(result, port, conf, units):
    """Checks each compiled unit's functions against the console's object of the unit, each kind of conversion the
    pass makes: the units, decomp.Units."""
    decomp = port.decomp
    function = conf["function"]
    kinds = [kind for kind, keys in KINDS.items() if conf[keys[0]]]
    definitions = result.definitions
    by_name = {}
    for definition in definitions.values():
        by_name.setdefault((definition.qualifiers, _spaced(definition.base)), []).append(definition)
    reviewed = {kind: {} for kind in kinds}
    for kind in kinds:
        key = KINDS[kind][2]
        for entry in conf[key]:
            file, symbol, count = entry.split()
            reviewed[kind][(decomp.path(file), symbol)] = (int(count), key, entry)
    named = {kind: set() for kind in kinds}
    read = functools.lru_cache(maxsize=None)(cwnames.parse)
    sources = {decomp.path(unit.source) for unit in units}
    matched = set()
    held = {kind: set() for kind in kinds}
    proven = dict.fromkeys(kinds, 0)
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
        console = function_code(path)
        present = {}
        for symbol in console:
            name = read(symbol)
            present.setdefault((tuple(name.qualifiers), _spaced(name.base)), []).append(name)
        for symbol in sorted(console):
            calls, words = console[symbol]
            counts = {CALL: calls.get(function, 0) if function else 0, FCTIWZ: words}
            name = read(symbol)
            candidates = by_name.get((tuple(name.qualifiers), _spaced(name.base)), ())
            found = _match(name, candidates, source, sources) if candidates else []
            if len(found) != 1:
                why = "no definition" if not found else \
                    f"{len(found)} definitions, " + ", ".join(decomp.relative(d.file) for d in found)
                for kind in kinds:
                    if counts[kind]:
                        result.unmatched.append((source, 0, symbol, label(conf, kind),
                                                 f"the console's {counts[kind]}; {why}"))
                continue
            definition = found[0]
            matched.add((definition.file, definition.offset))
            targets = [read(target) for target in calls if target != function]
            for kind in kinds:
                inside = set()
                inlined = _inlined(definition, kind, targets, present, definitions, inside)
                have = definition.found(kind) + definition.listed[kind] + inlined
                count = counts[kind]
                if not count and not have:
                    continue
                entry = (definition.file, definition.offset, symbol, label(conf, kind),
                         f"the console's {count}, {definition.counts(kind, inlined)}")
                if definition.kind != "decomp":
                    result.overridden.append(entry)
                    continue
                key = (definition.file, symbol)
                review = reviewed[kind].get(key)
                if have == count:
                    proven[kind] += 1
                    held[kind] |= inside
                elif review and review[0] == count and have:
                    named[kind].add(key)
                    result.reviewed.append(entry + (review[2],))
                else:
                    result.unproven.append(entry)
    targets = [unit for unit in units if unit.target]
    if not targets or len(missing) == len(targets):
        result.counts["proof skipped (no console objects)"] = len(targets)
        return
    if missing:
        raise Error(f"the console's objects of {len(missing)} units are missing, {missing[0]} first; the "
                    f"decompilation's configure writes them")
    for kind in kinds:
        for key in sorted(set(reviewed[kind]) - named[kind]):
            result.stale.append((None, 0) + reviewed[kind][key][1:])
        for place, definition in definitions.items():
            if definition.found(kind) and place not in matched and place not in held[kind] and \
                    definition.kind == "decomp":
                name = "::".join(definition.qualifiers + (definition.base,))
                result.absent.append((definition.file, definition.offset, name, label(conf, kind),
                                      definition.counts(kind)))
        result.counts[f"{label(conf, kind)}: functions proven"] = proven[kind]
