# SPDX-License-Identifier: GPL-3.0-or-later
"""The host64 rewrite pass (D54): on a host whose pointers are wider than the console's 32 bits, it types every
integer that holds an address as the port's address type, and spells explicitly each cast that cannot reach such an
integer. On a 32-bit target it finds nothing.

The walk records facts by the original files' offsets; the solve, over every unit's facts, finds the address slots
and makes the edits. A slot is storage with a declared narrow integer type, as a tuple (kind, a, b, depth): kind 'U'
a global or a field by its USR, 'L' a local by its file and offset, 'P' a function's parameter by its USR and index,
'R' its result, 'C' the type a cast spells by its file and offset; depth counts the pointers and arrays from the
declaration to the integer. Values: None, ('P', site) a pointer cast to an integer, ('W',) a read of an address
type's integer, ('R', slot) a slot's read, ('A', values) a sum, a mask, a join or a conditional of them, ('S', left,
right) a difference.

A slot widens when an address reaches it and something uses it as one. Reached: a seed, a slot another declaration
types as a pointer at its depth (fact PTR), a flow of a pointer cast or an address type's read, and an integer cast to
a pointer whose value carries no reached slot. Used: a seed, a slot declared elsewhere as a pointer, a value stored
into an integer as wide as a pointer or given where a variadic callee reads an address (fact N), and the terms of an
integer cast to a pointer; a use carries back through flows to the slots the value came from, but not through a
slot the pass cannot retype. A variadic callee reads an address by its literal format's %s, %p and %n (the literal
given, or a constant's), by each of a scanf's, and by every argument where its format is not a literal.
"""

import os
import re
from fnmatch import fnmatchcase

NAME = "host64"
VERSION = 2
DEFAULTS = {"unsigned": "uaddr", "signed": "saddr", "keep": []}
# The slot reasons that hide some of a class's uses from the walk: such a class may be used as an address.
UNSEEN = ("declared outside the decompilation", "its function is defined outside the decompilation",
          "defined outside the decompilation", "in a union", "a raw read", "a raw offset's read")
BUILTIN = {False: "__UINTPTR_TYPE__", True: "__INTPTR_TYPE__"}
# What --check counts: libclang's options for the conversions the pass removes. C++'s cast of a pointer to a smaller
# integer is an error but under -fms-extensions, where it is -Wpointer-to-int-cast or -Wvoid-pointer-to-int-cast.
CHECKED = ("-Wint-to-pointer-cast", "-Wpointer-to-int-cast", "-Wvoid-pointer-to-int-cast", "-Wint-conversion",
           "-Wincompatible-pointer-types")
CHECK_FLAGS = ["-Wint-to-pointer-cast", "-Wpointer-to-int-cast", "-Wvoid-pointer-to-int-cast", "-Wint-conversion",
               "-Wincompatible-pointer-types"]

# A printf conversion after its %: a position, flags, a width, a precision, a length and the conversion.
_CONVERSION = re.compile(r"(\d+\$)?[-+ #0']*(\*|\d+)?(?:\.(\*|\d*))?(?:hh|h|ll|l|L|q|j|z|t)?([diouxXeEfFgGaAcCsSpn])")
_ESCAPE = re.compile(r"\\(x[0-9A-Fa-f]+|[0-7]{1,3}|.)", re.S)
_BUILTIN_NAME = re.compile(rb"\b__U?INTPTR_TYPE__\b")
_BUILTIN_RUN = re.compile(rb"(?:\b(?:unsigned|signed|int|long|short)\b\s*)+")
_TAIL = re.compile(rb"(?:\s|\*|&|\(|\b(?:const|volatile|restrict|__restrict|__restrict__)\b|"
                   rb"\b[A-Za-z_]\w*\s*::|::|/\*.*?\*/|//[^\n]*\n)*", re.S)


def config(table):
    out = dict(DEFAULTS)
    out.update(table or {})
    return out


def _literal(spellings):
    """The text of a narrow string literal's tokens, or None for a wide one or a token that is not a literal."""
    parts = []
    for spelling in spellings:
        if len(spelling) < 2 or spelling[0] != '"' or spelling[-1] != '"':
            return None
        parts.append(_ESCAPE.sub(lambda m: chr(int(m.group(1)[1:], 16) % 256) if m.group(1)[0] == "x" else
                                 chr(int(m.group(1), 8) % 256) if m.group(1)[0].isdigit() else "_", spelling[1:-1]))
    return "".join(parts)


def format_addresses(text):
    """The indexes of the arguments after a printf format that it reads as addresses, by %s, %S, %p and %n, or None
    where it names its arguments by position. A conversion it cannot read ends the format, as it ends the C
    libraries' and MSL's printing."""
    found = set()
    index = 0
    i = 0
    while True:
        i = text.find("%", i)
        if i < 0 or i + 1 >= len(text):
            return found
        if text[i + 1] == "%":
            i += 2
            continue
        m = _CONVERSION.match(text, i + 1)
        if m is None:
            return found
        if m.group(1):
            return None
        index += (m.group(2) == "*") + (m.group(3) == "*")
        if m.group(4) in "sSpn":
            found.add(index)
        index += 1
        i = m.end()


class _Cursors:
    """Values by cursor in one unit. libclang's hash of a cursor is 32 bits, which two cursors may share, so each is
    found by libclang's own comparison."""

    def __init__(self):
        self.by_hash = {}

    def get(self, cursor):
        for other, value in self.by_hash.get(cursor.hash, ()):
            if other == cursor:
                return value
        return None

    def put(self, cursor, value):
        entries = self.by_hash.setdefault(cursor.hash, [])
        for i, (other, _) in enumerate(entries):
            if other == cursor:
                entries[i] = (other, value)
                return
        entries.append((cursor, value))


class Walk:
    """The facts of the declarations a parse holds, into ctx's buckets by each declaration's file."""

    def __init__(self, ctx):
        self.ctx = ctx
        ci = ctx.ci
        self.ci = ci
        K = ci.CursorKind
        T = ci.TypeKind
        self.K = K
        self.T = T
        self.ints = {T.INT, T.UINT, T.LONG, T.ULONG, T.SHORT, T.USHORT, T.SCHAR, T.UCHAR, T.CHAR_S, T.CHAR_U,
                     T.LONGLONG, T.ULONGLONG, T.CHAR16, T.CHAR32, T.WCHAR}
        self.signed = {T.INT, T.LONG, T.SHORT, T.SCHAR, T.CHAR_S, T.LONGLONG}
        self.arrays = {T.CONSTANTARRAY, T.INCOMPLETEARRAY, T.VARIABLEARRAY, T.DEPENDENTSIZEDARRAY}
        self.refs = {T.LVALUEREFERENCE, T.RVALUEREFERENCE}
        self.functions = {K.FUNCTION_DECL, K.CXX_METHOD, K.CONSTRUCTOR, K.DESTRUCTOR, K.CONVERSION_FUNCTION,
                          K.FUNCTION_TEMPLATE}
        self.records = {K.STRUCT_DECL, K.CLASS_DECL, K.UNION_DECL}
        self.templates = {K.CLASS_TEMPLATE, K.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION}
        self.casts = {K.CSTYLE_CAST_EXPR, K.CXX_STATIC_CAST_EXPR, K.CXX_REINTERPRET_CAST_EXPR,
                      K.CXX_FUNCTIONAL_CAST_EXPR, K.CXX_CONST_CAST_EXPR}
        B = ci.BinaryOperator
        self.B = B
        self.compound = {B.AddAssign, B.SubAssign, B.OrAssign, B.AndAssign, B.XorAssign}
        conf = ctx.config
        self.names = {conf["unsigned"], conf["signed"], "uintptr_t", "intptr_t"}
        self.spelled = (conf["unsigned"], conf["signed"])
        self.declared = {}
        self.keep = list(conf["keep"])
        self.width = ctx.pointer_width
        self.cxx = ctx.language == "c++"
        self.facts = None
        self.tmpl = False
        self.fn = None
        self.fn_type = None
        self.callees = _Cursors()
        self.params = _Cursors()

    # types

    def narrow(self, t):
        """A canonical type is a narrow integer: an integer, not bool or an enumeration, of 32 bits, below the host's
        pointer width."""
        return t.kind in self.ints and self.width > 32 and t.get_size() == 4

    def small(self, t):
        return t.kind in self.ints and t.get_size() * 8 < self.width

    def strip(self, t):
        """(the canonical type under t's references, pointers and arrays, their count)."""
        t = t.get_canonical()
        if t.kind in self.refs:
            t = t.get_pointee().get_canonical()
        depth = 0
        while True:
            if t.kind == self.T.POINTER:
                t = t.get_pointee().get_canonical()
            elif t.kind in self.arrays:
                t = t.element_type.get_canonical()
            else:
                return t, depth
            depth += 1

    def is_address(self, t):
        """An integer of the pointer's width whose type names an address type."""
        c = t.get_canonical()
        if c.kind not in self.ints or c.get_size() * 8 != self.width:
            return False
        for _ in range(16):
            k = t.kind
            if k == self.T.ELABORATED:
                t = t.get_named_type()
            elif k == self.T.TYPEDEF:
                declaration = t.get_declaration()
                if declaration.spelling in self.names:
                    return True
                t = declaration.underlying_typedef_type
            else:
                return False
        return False

    def wide(self, t):
        """A pointer, or an integer of the pointer's width: what a narrow integer cannot hold."""
        c = t.get_canonical()
        return c.kind == self.T.POINTER or (c.kind in self.ints and c.get_size() * 8 >= self.width)

    def sugar_base(self, t):
        for _ in range(32):
            k = t.kind
            if k == self.T.ELABORATED:
                t = t.get_named_type()
            elif k == self.T.POINTER or k in self.refs:
                t = t.get_pointee()
            elif k in self.arrays:
                t = t.element_type
            else:
                return t
        return t

    # places

    def at(self, location):
        """(physical file, offset, spelled in that file at that offset) of a location."""
        ctx = self.ctx
        file, offset = ctx.file_location(location)
        if file is None:
            return None, 0, False
        spelled = ctx.spelling_location(location) == (file, offset)
        return ctx.name(file), offset, spelled

    def origin(self, physical, offset):
        return self.ctx.origin(physical, offset)

    def span(self, start, end, expect=None):
        """(kind, original, begin, end) of the text from start to end where it is spelled in one file, maps to the
        original, and reads expect; else a reason."""
        a_file, a, a_ok = self.at(start)
        b_file, b, b_ok = self.at(end)
        if a_file is None or a_file != b_file or not (a_ok and b_ok) or b < a:
            return "in a macro"
        if expect is not None and self.ctx.data(a_file)[a:b] != expect:
            return "in a macro"
        first = self.origin(a_file, a)
        last = self.origin(b_file, b)
        if first is None or last is None:
            return "in an override's text"
        return first[0], first[1], first[2], last[2]

    def point(self, location):
        """(kind, original, offset) where a location is spelled, or None."""
        file, offset, spelled = self.at(location)
        if file is None or not spelled:
            return None
        return self.origin(file, offset)

    def site(self, cursor):
        """The original's (file, offset) of an expression, which names its site, or None."""
        file, offset, _ = self.at(cursor.extent.start)
        if file is None:
            return None
        found = self.origin(file, offset)
        if found is None:
            return None
        return found[1], found[2]

    def reason_at(self, kind, original):
        if self.tmpl:
            return "in a template"
        if kind == "port":
            return "in the port's own files"
        if kind != "decomp":
            return "outside the decompilation"
        if self.keep:
            relative = self.ctx.relative(original)
            if any(fnmatchcase(relative, pattern) for pattern in self.keep):
                return "kept by [rewrite.host64] keep"
        return ""

    # keys

    def key_of(self, declaration):
        k = declaration.kind
        K = self.K
        if k == K.PARM_DECL:
            found = self.params.get(declaration)
            if found is not None:
                return found
            parent = declaration.semantic_parent
            if parent is None or parent.kind not in self.functions:
                return None
            for i, argument in enumerate(parent.get_arguments()):
                if argument == declaration:
                    key = ("P", parent.get_usr(), i)
                    self.params.put(declaration, key)
                    return key
            return None
        if k == K.VAR_DECL and declaration.linkage == self.ci.LinkageKind.NO_LINKAGE:
            place = self.point(declaration.location)
            return ("L", place[1], place[2]) if place else None
        if k in (K.VAR_DECL, K.FIELD_DECL):
            usr = declaration.get_usr()
            return ("U", usr, 0) if usr else None
        return None

    # facts

    def add(self, *fact):
        self.facts.append(fact)

    def declare(self, cursor, key, kind, t, extra_reason=""):
        """Records a declaration of a narrow slot: its type's specifier's span, where it can be retyped. Of a global's,
        a field's, a parameter's or a result's declaration, it also records each depth where its type is a pointer."""
        if key is None:
            return None
        if key[0] in ("U", "P", "R"):
            self.pointer_depths(key, t)
        base, depth = self.strip(t)
        if not self.narrow(base):
            return None
        slot = key + (depth,)
        spec = self.specifier(cursor, t)
        if isinstance(spec, str):
            place = self.point(cursor.location) or self.point(cursor.extent.start)
            if place is None:
                return slot
            self.add("D", slot, kind, place[1], place[2], place[2], cursor.spelling, base.kind in self.signed,
                     extra_reason or spec)
            return slot
        origin_kind, original, begin, end = spec
        reason = extra_reason or self.reason_at(origin_kind, original)
        self.add("D", slot, kind, original, begin, end, cursor.spelling, base.kind in self.signed, reason)
        return slot

    def pointer_depths(self, key, t):
        """Records each depth of t, counted as strip counts it, where t is a pointer: another declaration of the same
        name that types it as a narrow integer there declares an address's storage."""
        t = t.get_canonical()
        if t.kind in self.refs:
            t = t.get_pointee().get_canonical()
        depth = 0
        while True:
            if t.kind == self.T.POINTER:
                self.add("PTR", key + (depth,))
                t = t.get_pointee().get_canonical()
            elif t.kind in self.arrays:
                t = t.element_type.get_canonical()
            else:
                return
            depth += 1

    def specifier(self, cursor, t):
        """(kind, original, begin, end) of the specifier that spells declaration cursor's base integer type, or a
        reason it has none the pass can edit."""
        base = self.sugar_base(t)
        T = self.T
        if base.kind == T.TYPEDEF:
            if not self.narrow(base.get_canonical()):
                return "a typedef holds its pointer"
            declaration = base.get_declaration()
            name = declaration.spelling.encode()
            usr = declaration.get_usr()
            name_place = self.at(cursor.location)
            for child in cursor.get_children():
                if child.kind == self.K.TYPE_REF and child.referenced is not None and \
                        child.referenced.get_usr() == usr:
                    found = self.span(child.extent.start, child.extent.end, name)
                    if isinstance(found, str):
                        return found
                    child_place = self.at(child.extent.start)
                    if cursor.spelling and child_place[0] == name_place[0] and child_place[1] > name_place[1]:
                        continue
                    data = self.ctx.data(child_place[0])
                    before = data[:child_place[1]].rstrip()
                    if before.endswith(b"::"):
                        return "a qualified type name"
                    return found
            return "no type name to edit"
        if base.kind in self.ints and base.get_canonical().kind == base.kind:
            start_file, start, start_ok = self.at(cursor.extent.start)
            operand = self.operand(cursor) if cursor.kind in self.casts else None
            if cursor.spelling:
                end_file, end, end_ok = self.at(cursor.location)
            elif operand is not None:
                end_file, end, end_ok = self.at(operand.extent.start)
            else:
                end_file, end, end_ok = self.at(cursor.extent.end)
            if start_file is None or start_file != end_file or not (start_ok and end_ok) or end < start:
                return "in a macro"
            data = self.ctx.data(start_file)
            region = data[start:end]
            if operand is not None:
                # A cast's type name ends at its closing parenthesis, or its angle bracket for a named cast.
                close = region.rfind(b")" if cursor.kind == self.K.CSTYLE_CAST_EXPR else b">")
                if close >= 0:
                    region = region[:close]
            runs = list(_BUILTIN_RUN.finditer(region))
            if not runs:
                return "no type name to edit"
            run = runs[-1]
            tail = region[run.end():]
            if _TAIL.fullmatch(tail) is None:
                return "no type name to edit"
            text = run.group(0).rstrip()
            begin = start + run.start()
            first = self.origin(start_file, begin)
            last = self.origin(start_file, begin + len(text))
            if first is None or last is None:
                return "in an override's text"
            return first[0], first[1], first[2], last[2]
        return "no type name to edit"

    # the walk

    def run(self, tu):
        if self.width <= 32:
            return
        self.top(tu.cursor)
        self.visibility(tu.spelling)

    def visibility(self, main):
        """From where in each file it reads the unit has declared each name the pass spells: VIS (file, name, offset)
        in each file that leads to its declaration, from that declaration or from the directive that includes the
        file it is in; HID (file, name) in each other file the unit reads before it; and nothing in a file it reads
        after it. Its main file's facts, as every unit has its own: libclang names a file's inclusion only where a
        unit first includes it, so the inclusions in a header's own facts miss each one an earlier header made."""
        facts = self.ctx.bucket(main)
        if facts is None:
            return
        main = os.path.normpath(main)
        first = {}
        for source, location, included in self.ctx.inclusions:
            known = first.get(included)
            if known is None or location < known[1]:
                first[included] = (source, location)
        files = [(file, self.ctx.origin_path(file)) for file in sorted(set(first) | {main})]
        for name in self.spelled:
            declared = self.declared.get(name)
            chain = {}
            if declared is not None:
                file, location = self.at(declared)[0], declared
                while file is not None and file not in chain:
                    chain[file] = location
                    file, location = first.get(file, (None, None))
            for file, original in files:
                if original is None:
                    continue
                if file in chain:
                    place = self.point(chain[file])
                    facts.append(("HID", original, name) if place is None else ("VIS", original, name, place[2]))
                elif declared is None or (file != main and not declared < first[file][1]):
                    facts.append(("HID", original, name))

    def top(self, cursor):
        K = self.K
        for child in cursor.get_children():
            k = child.kind
            if k in (K.NAMESPACE, K.LINKAGE_SPEC, K.UNEXPOSED_DECL):
                self.top(child)
                continue
            if k in (K.TYPEDEF_DECL, K.TYPE_ALIAS_DECL) and child.spelling in self.spelled and \
                    child.spelling not in self.declared and self.is_address(child.type):
                self.declared[child.spelling] = child.location
            file, _, _ = self.at(child.location)
            if file is None:
                continue
            facts = self.ctx.bucket(file)
            if facts is None:
                continue
            self.facts = facts
            self.tmpl = False
            self.declaration(child)

    def declaration(self, cursor, in_union=False):
        K = self.K
        k = cursor.kind
        if k in self.functions:
            saved = self.tmpl
            self.tmpl = self.tmpl or k == K.FUNCTION_TEMPLATE
            self.function(cursor)
            self.tmpl = saved
        elif k == K.VAR_DECL:
            self.variable(cursor)
        elif k in self.records or k in self.templates:
            saved = self.tmpl
            self.tmpl = self.tmpl or k in self.templates
            self.record(cursor, in_union or k == K.UNION_DECL)
            self.tmpl = saved
        elif k in (K.TYPEDEF_DECL, K.TYPE_ALIAS_DECL):
            for child in cursor.get_children():
                if child.kind in self.records and child.is_definition():
                    self.declaration(child)
        elif k in (K.NAMESPACE, K.LINKAGE_SPEC, K.UNEXPOSED_DECL):
            for child in cursor.get_children():
                self.declaration(child)

    def record(self, cursor, in_union):
        K = self.K
        for child in cursor.get_children():
            k = child.kind
            if k == K.FIELD_DECL:
                reason = "in a union" if in_union else ("a bit-field" if child.is_bitfield() else "")
                self.declare(child, self.key_of(child), "field", child.type, reason)
            elif k in self.records or k in self.templates or k in self.functions or k == K.VAR_DECL:
                self.declaration(child, in_union and k in self.records)

    def function(self, cursor):
        K = self.K
        usr = cursor.get_usr()
        if not usr:
            return
        if cursor.kind not in (K.CONSTRUCTOR, K.DESTRUCTOR, K.CONVERSION_FUNCTION):
            self.declare(cursor, ("R", usr, 0), "ret", cursor.result_type)
        arguments = list(cursor.get_arguments())
        for i, argument in enumerate(arguments):
            self.params.put(argument, ("P", usr, i))
            self.declare(argument, ("P", usr, i), "param", argument.type)
        if cursor.kind == K.CXX_METHOD:
            for overridden in self.ctx.overridden(cursor):
                self.add("V", usr, overridden)
        if not cursor.is_definition():
            return
        place = self.point(cursor.location)
        if place is not None and place[0] == "decomp" and not self.tmpl:
            self.add("DEF", usr)
        saved = self.fn, self.fn_type
        self.fn, self.fn_type = usr, cursor.result_type
        children = list(cursor.get_children())
        for i, child in enumerate(children):
            if child.kind == K.MEMBER_REF and child.referenced is not None and \
                    child.referenced.kind == K.FIELD_DECL and i + 1 < len(children):
                field = child.referenced
                self.flow(self.key_of(field), 0, field.type, children[i + 1])
            elif child.kind == K.COMPOUND_STMT:
                self.visit(child)
            elif child.kind not in (K.PARM_DECL, K.TYPE_REF, K.NAMESPACE_REF, K.TEMPLATE_REF) and \
                    child.kind.is_expression():
                self.visit(child)
        self.fn, self.fn_type = saved

    def variable(self, cursor):
        K = self.K
        key = self.key_of(cursor)
        local = key is not None and key[0] == "L"
        external = cursor.linkage in (self.ci.LinkageKind.EXTERNAL, self.ci.LinkageKind.UNIQUE_EXTERNAL)
        kind = "ext" if external and not local else "var"
        self.declare(cursor, key, kind, cursor.type)
        # libclang does not count a C tentative definition (no initializer, no extern) as a definition
        defines = cursor.is_definition() or (cursor.storage_class == self.ci.StorageClass.NONE and
                                             cursor.semantic_parent.kind not in self.records)
        if external and not local and defines:
            place = self.point(cursor.location)
            if place is not None and place[0] == "decomp" and not self.tmpl:
                self.add("DEF", cursor.get_usr())
        init = None
        for child in cursor.get_children():
            if child.kind.is_expression():
                init = child
        if init is not None and key is not None:
            self.flow(key, 0, cursor.type, init)
            self.visit(init)

    # flows

    def flow(self, key, depth, t, e):
        """A value of e stored into the storage (key, depth) of type t."""
        if self.tmpl or self.sink(t, e) or key is None:
            return
        K = self.K
        T = self.T
        if e.kind == K.INIT_LIST_EXPR:
            self.init_list(key, depth, t, e)
            return
        c = t.get_canonical()
        if c.kind in self.refs:
            target = self.loc(e)
            self.join(key, depth, c.get_pointee().get_canonical(), target, e.type.get_canonical())
            return
        if self.narrow(c):
            self.add("F", key + (depth,), self.value(e))
            return
        if c.kind == T.POINTER:
            et = self.source_type(e)
            if et.kind == T.POINTER:
                self.join(key, depth + 1, c.get_pointee().get_canonical(), self.pv(e),
                          et.get_pointee().get_canonical())
            elif et.kind in self.arrays:
                found = self.loc(self.inner(e))
                source = (found[0], found[1] + 1) if found else None
                self.join(key, depth + 1, c.get_pointee().get_canonical(), source,
                          et.element_type.get_canonical())

    def sink(self, t, e):
        """A value of e stored into an integer of the pointer's width, which can hold an address: N, a use of the
        value as one. True when t is such an integer."""
        c = t.get_canonical()
        if c.kind not in self.ints or c.get_size() * 8 < self.width:
            return False
        v = self.value(e)
        if v is not None and v != ("W",):
            self.add("N", v)
        return True

    def source_type(self, e):
        """The canonical type of e's pointer under the implicit conversions over it: C converts a pointer to another
        pointer type without a cast, and the storage it points at keeps its own type."""
        K = self.K
        T = self.T
        while e.kind in (K.PAREN_EXPR, K.UNEXPOSED_EXPR):
            child = self.only_child(e)
            if child is None or not child.kind.is_expression():
                break
            ct = child.type.get_canonical()
            if ct.kind != T.POINTER and ct.kind not in self.arrays:
                break
            e = child
        return e.type.get_canonical()

    def join(self, key, depth, dt, source, st):
        """The storage (key, depth) of type dt and source's storage of type st are one: the same integers, or an
        address given where a narrow integer is declared."""
        T = self.T
        k2, d2 = source if source else (None, 0)
        for _ in range(8):
            dn, sn = self.narrow(dt), self.narrow(st)
            if dn and sn:
                if source:
                    self.add("J", key + (depth,), k2 + (d2,))
                return
            if dn and self.wide(st):
                self.add("Q", key + (depth,))
                return
            if sn and self.wide(dt) and source:
                self.add("Q", k2 + (d2,))
                return
            if dt.kind == T.POINTER and st.kind == T.POINTER:
                dt, st = dt.get_pointee().get_canonical(), st.get_pointee().get_canonical()
                depth += 1
                d2 += 1
                continue
            return

    def init_list(self, key, depth, t, e):
        T = self.T
        K = self.K
        c = t.get_canonical()
        children = list(e.get_children())
        for child in children:
            place = self.at(child.extent.start)
            if place[0] is not None and self.ctx.data(place[0])[place[1]:place[1] + 1] in (b".", b"["):
                return
        if c.kind == T.RECORD:
            fields = list(c.get_fields())
            if len(children) > len(fields):
                return
            for field, child in zip(fields, children):
                ft = field.type.get_canonical()
                if (ft.kind == T.RECORD or ft.kind in self.arrays) and child.kind != K.INIT_LIST_EXPR:
                    return
                self.flow(self.key_of(field), 0, field.type, child)
        elif c.kind in self.arrays:
            element = c.element_type
            et = element.get_canonical()
            for child in children:
                if (et.kind == T.RECORD or et.kind in self.arrays) and child.kind != K.INIT_LIST_EXPR:
                    return
                self.flow(key, depth + 1, element, child)

    # expressions

    def inner(self, e):
        """e under its parentheses and implicit conversions that keep its type."""
        K = self.K
        while e.kind in (K.PAREN_EXPR, K.UNEXPOSED_EXPR):
            children = list(e.get_children())
            if len(children) != 1:
                return e
            e = children[0]
        return e

    def only_child(self, e):
        children = list(e.get_children())
        return children[0] if len(children) == 1 else None

    def operand(self, e):
        """A cast's operand: its last child that is an expression."""
        found = None
        for child in e.get_children():
            if child.kind.is_expression():
                found = child
        return found

    def unary(self, e):
        """A unary operator's spelling, read from the source: '*', '&', '-', '~', '!', '+', '++', '--', or ''."""
        file, offset, spelled = self.at(e.extent.start)
        if file is None or not spelled:
            return ""
        data = self.ctx.data(file)
        two = data[offset:offset + 2]
        if two in (b"++", b"--"):
            return two.decode()
        one = data[offset:offset + 1]
        if one in (b"*", b"&", b"-", b"~", b"!", b"+"):
            return one.decode()
        end_file, end, _ = self.at(e.extent.end)
        if end_file == file and data[end - 2:end] in (b"++", b"--"):
            return data[end - 2:end].decode()
        return ""

    def loc(self, e):
        """(key, depth) of the storage lvalue e denotes, or None."""
        if e is None:
            return None
        K = self.K
        k = e.kind
        if k == K.DECL_REF_EXPR:
            declaration = e.referenced
            if declaration is not None and declaration.kind in (K.VAR_DECL, K.PARM_DECL):
                key = self.key_of(declaration)
                return (key, 0) if key else None
            return None
        if k == K.MEMBER_REF_EXPR:
            declaration = e.referenced
            if declaration is not None and declaration.kind == K.FIELD_DECL:
                key = self.key_of(declaration)
                return (key, 0) if key else None
            return None
        if k in (K.PAREN_EXPR, K.UNEXPOSED_EXPR):
            child = self.only_child(e)
            if child is not None and child.type.get_canonical().spelling == e.type.get_canonical().spelling:
                return self.loc(child)
            return None
        if k == K.ARRAY_SUBSCRIPT_EXPR:
            children = list(e.get_children())
            return self.pv(children[0]) if children else None
        if k == K.UNARY_OPERATOR and self.unary(e) == "*":
            return self.pv(self.only_child(e))
        return None

    def pv(self, e):
        """(key, depth) of the storage a pointer e points at, or None."""
        if e is None:
            return None
        K = self.K
        T = self.T
        k = e.kind
        t = e.type.get_canonical()
        if k == K.PAREN_EXPR:
            return self.pv(self.only_child(e))
        if k == K.UNEXPOSED_EXPR:
            child = self.only_child(e)
            if child is None:
                return None
            ct = child.type.get_canonical()
            if ct.kind in self.arrays:
                found = self.loc(child)
                return (found[0], found[1] + 1) if found else None
            if ct.kind == T.POINTER:
                return self.pv(child)
            return None
        if k in (K.DECL_REF_EXPR, K.MEMBER_REF_EXPR, K.ARRAY_SUBSCRIPT_EXPR) or \
                (k == K.UNARY_OPERATOR and self.unary(e) == "*"):
            if t.kind == T.POINTER or t.kind in self.arrays:
                found = self.loc(e)
                return (found[0], found[1] + 1) if found else None
            return None
        if k == K.UNARY_OPERATOR and self.unary(e) == "&":
            return self.loc(self.only_child(e))
        if k == K.CALL_EXPR:
            callee = e.referenced
            if callee is not None and callee.kind in self.functions:
                return (("R", callee.get_usr(), 0), 1)
            return None
        if k == K.BINARY_OPERATOR:
            op = e.binary_operator
            if op in (self.B.Add, self.B.Sub):
                for child in e.get_children():
                    if child.type.get_canonical().kind in (T.POINTER,) or \
                            child.type.get_canonical().kind in self.arrays:
                        return self.pv(child)
            return None
        if k == K.CONDITIONAL_OPERATOR:
            children = list(e.get_children())
            return self.pv(children[1]) if len(children) == 3 else None
        if k in self.casts and t.kind == T.POINTER:
            base, depth = self.strip(t)
            if self.narrow(base):
                where = self.site(e)
                return (("C", where[0], where[1]), depth) if where else None
            operand = self.operand(e)
            if operand is not None and operand.type.get_canonical().kind == T.POINTER and \
                    base.kind in (T.VOID, T.CHAR_S, T.CHAR_U, T.SCHAR, T.UCHAR):
                return None
            return None
        return None

    def is_constant(self, e):
        K = self.K
        k = e.kind
        if k in (K.INTEGER_LITERAL, K.CHARACTER_LITERAL, K.CXX_BOOL_LITERAL_EXPR, K.CXX_NULL_PTR_LITERAL_EXPR,
                 K.GNU_NULL_EXPR, K.CXX_UNARY_EXPR):
            return True
        if k == K.DECL_REF_EXPR:
            declaration = e.referenced
            return declaration is not None and declaration.kind == K.ENUM_CONSTANT_DECL
        if k in (K.PAREN_EXPR, K.UNEXPOSED_EXPR, K.UNARY_OPERATOR) or k in self.casts:
            children = [c for c in e.get_children() if c.kind.is_expression()]
            return len(children) == 1 and self.is_constant(children[0])
        if k == K.BINARY_OPERATOR:
            children = list(e.get_children())
            return len(children) == 2 and all(self.is_constant(c) for c in children)
        if k == K.CONDITIONAL_OPERATOR:
            children = list(e.get_children())
            return all(self.is_constant(c) for c in children)
        return False

    def is_address_cast(self, e):
        """e, under parentheses, is an explicit cast to an address type. C++ gives an integer cast's conversion as an
        implicit one under it, between integers."""
        K = self.K
        while e is not None and e.kind in (K.PAREN_EXPR, K.UNEXPOSED_EXPR):
            child = self.only_child(e)
            if e.kind == K.UNEXPOSED_EXPR and child is not None and \
                    e.type.get_canonical().spelling != child.type.get_canonical().spelling and \
                    (e.type.get_canonical().kind not in self.ints or child.type.get_canonical().kind not in self.ints):
                return False
            e = child
        if e is None or e.kind not in self.casts:
            return False
        t = e.type
        return self.is_address(t) or self.spelled_builtin(e)

    def declared_builtin(self, declaration):
        """A declaration of an integer of the pointer's width that spells __UINTPTR_TYPE__ or __INTPTR_TYPE__, as
        the pass does where the address type's name is not declared: its type names an address type."""
        if declaration is None:
            return False
        t = declaration.result_type if declaration.kind in self.functions else declaration.type
        c = t.get_canonical()
        if c.kind not in self.ints or c.get_size() * 8 != self.width:
            return False
        start_file, start, _ = self.at(declaration.extent.start)
        end_file, end, _ = self.at(declaration.location)
        if start_file is None or start_file != end_file or end < start:
            return False
        return _BUILTIN_NAME.search(self.ctx.data(start_file)[start:end]) is not None

    def spelled_builtin(self, e):
        file, offset, spelled = self.at(e.extent.start)
        if file is None or not spelled:
            return False
        data = self.ctx.data(file)
        head = data[offset:offset + 64]
        return head.startswith(b"(__UINTPTR_TYPE__)") or head.startswith(b"(__INTPTR_TYPE__)")

    def value(self, e):
        """The abstract value of an integer expression."""
        if e is None:
            return None
        K = self.K
        T = self.T
        k = e.kind
        t = e.type.get_canonical()
        if k == K.PAREN_EXPR:
            return self.value(self.only_child(e))
        if k == K.UNEXPOSED_EXPR:
            child = self.only_child(e)
            if child is None:
                return None
            ct = child.type.get_canonical()
            if t.kind in self.ints and ct.kind == T.POINTER and not self.cxx:
                where = self.site(e)
                return ("P", where) if where else None
            if t.kind in self.ints and ct.kind in self.ints:
                return self.value(child)
            return None
        if k in self.casts:
            operand = self.operand(e)
            if operand is None or t.kind not in self.ints:
                return None
            ot = operand.type.get_canonical()
            if ot.kind == T.POINTER or ot.kind in self.arrays or ot.kind == T.FUNCTIONPROTO:
                if t.get_size() * 8 < self.width:
                    where = self.site(e)
                    return ("P", where) if where else None
                return ("W",)
            if ot.kind in self.ints:
                if self.is_address(e.type) or self.spelled_builtin(e):
                    return ("W",)
                if self.narrow(t):
                    if self.is_address_cast(operand):
                        return None
                    where = self.site(e)
                    return ("R", ("C", where[0], where[1], 0)) if where else None
                return None
            return None
        if k in (K.DECL_REF_EXPR, K.MEMBER_REF_EXPR, K.ARRAY_SUBSCRIPT_EXPR) or \
                (k == K.UNARY_OPERATOR and self.unary(e) == "*"):
            if self.narrow(t):
                found = self.loc(e)
                return ("R", found[0] + (found[1],)) if found else None
            if self.is_address(e.type) or (k != K.UNARY_OPERATOR and self.declared_builtin(e.referenced)):
                return ("W",)
            return None
        if k == K.CALL_EXPR:
            callee = e.referenced
            if callee is not None and callee.kind in self.functions and self.narrow(t):
                return ("R", ("R", callee.get_usr(), 0, 0))
            if self.is_address(e.type) or (callee is not None and callee.kind in self.functions and
                                           self.declared_builtin(callee)):
                return ("W",)
            return None
        if k == K.BINARY_OPERATOR:
            if t.kind not in self.ints:
                return None
            op = e.binary_operator
            B = self.B
            children = list(e.get_children())
            if len(children) != 2:
                return None
            if op in (B.Add, B.Or, B.And, B.Xor):
                values = tuple(v for v in (self.value(children[0]), self.value(children[1])) if v is not None)
                return ("A", values) if values else None
            if op == B.Sub:
                left = self.value(children[0])
                return ("S", left, self.value(children[1])) if left is not None else None
            if op == B.Comma or op == B.Assign or op in self.compound:
                return self.value(children[1] if op == B.Comma else children[0])
            return None
        if k == K.CONDITIONAL_OPERATOR:
            children = list(e.get_children())
            values = tuple(v for v in (self.value(c) for c in children[1:]) if v is not None)
            return ("A", values) if values else None
        if k == K.UNARY_OPERATOR and self.unary(e) in ("++", "--"):
            return self.value(self.only_child(e))
        return None

    # sites

    def visit(self, cursor):
        """Each statement and expression under cursor: its flows and its sites."""
        K = self.K
        T = self.T
        stack = [cursor]
        while stack:
            e = stack.pop()
            k = e.kind
            children = list(e.get_children())
            if k == K.DECL_STMT:
                for child in children:
                    if child.kind == K.VAR_DECL:
                        self.variable(child)
                    elif child.kind in self.records:
                        self.declaration(child)
                continue
            if k == K.LAMBDA_EXPR:
                continue
            if k == K.RETURN_STMT and children and self.fn_type is not None and self.fn is not None:
                self.flow(("R", self.fn, 0), 0, self.fn_type, children[0])
            elif k == K.BINARY_OPERATOR and len(children) == 2:
                op = e.binary_operator
                if op == self.B.Assign or op in self.compound:
                    found = self.loc(children[0])
                    if op == self.B.Assign:
                        self.flow(found[0] if found else None, found[1] if found else 0, children[0].type,
                                  children[1])
                    elif self.tmpl or self.sink(children[0].type, children[1]):
                        pass
                    elif found is not None and self.narrow(children[0].type.get_canonical()):
                        self.add("F", found[0] + (found[1],), self.value(children[1]))
            elif k == K.CALL_EXPR:
                self.call(e, children)
            elif k == K.DECL_REF_EXPR:
                declaration = e.referenced
                if declaration is not None and declaration.kind in self.functions and \
                        self.callees.get(e) is None:
                    self.add("T", declaration.get_usr())
            elif k in self.casts:
                self.cast(e)
            elif k == K.UNEXPOSED_EXPR and not self.cxx and len(children) == 1:
                self.implicit(e, children[0])
            stack.extend(reversed(children))

    def call(self, e, children):
        K = self.K
        if children:
            callee = children[0]
            while callee.kind in (K.UNEXPOSED_EXPR, K.PAREN_EXPR):
                inner = self.only_child(callee)
                if inner is None:
                    break
                callee = inner
            if callee.kind in (K.DECL_REF_EXPR, K.MEMBER_REF_EXPR):
                self.callees.put(callee, True)
        if self.tmpl:
            return
        function = e.referenced
        arguments = list(e.get_arguments())
        if function is None or function.kind not in self.functions or function.spelling.startswith("operator"):
            for argument in arguments:
                self.add("F", None, self.value(argument))
            return
        usr = function.get_usr()
        parameters = list(function.get_arguments())
        addresses = self.variadic(function, parameters, arguments)
        for i, argument in enumerate(arguments):
            if i < len(parameters):
                self.flow(("P", usr, i), 0, parameters[i].type, argument)
            elif addresses is None or i - len(parameters) in addresses:
                v = self.value(argument)
                if v is not None and v != ("W",):
                    self.add("N", v)
            else:
                self.add("F", None, self.value(argument))

    def variadic(self, function, parameters, arguments):
        """The indexes of the arguments after a variadic function's parameters that it reads as addresses, or None
        for every one: each of a scanf's, the %s, %p and %n of a literal printf format, given as the last parameter or
        by a constant that holds one, and every one where the format is not a literal. Empty for a function that is
        not variadic."""
        if len(arguments) <= len(parameters) or not parameters or not function.type.is_function_variadic():
            return set()
        if function.spelling.endswith("scanf"):
            return None
        t = parameters[-1].type.get_canonical()
        if t.kind != self.T.POINTER or t.get_pointee().get_canonical().kind not in (self.T.CHAR_S, self.T.CHAR_U):
            return None
        e = self.literal(arguments[len(parameters) - 1])
        if e is None:
            return None
        text = _literal([token.spelling for token in e.get_tokens()])
        return None if text is None else format_addresses(text)

    def literal(self, e):
        """The string literal an expression gives: the literal itself, or the one a constant's definition holds, a
        const char array or a const pointer to const char."""
        K = self.K
        while e is not None and e.kind in (K.UNEXPOSED_EXPR, K.PAREN_EXPR):
            e = self.only_child(e)
        if e is not None and e.kind == K.DECL_REF_EXPR and e.referenced is not None and \
                e.referenced.kind == K.VAR_DECL:
            definition = e.referenced.get_definition() or e.referenced
            t = definition.type.get_canonical()
            # Clang keeps an array's const on the array's type, and a pointer's pointee's on the pointee.
            if t.kind in self.arrays:
                constant = t.is_const_qualified() or t.element_type.is_const_qualified()
            else:
                constant = t.kind == self.T.POINTER and t.is_const_qualified() and \
                    t.get_pointee().is_const_qualified()
            if not constant:
                return None
            e = None
            for child in definition.get_children():
                if child.kind not in (K.TYPE_REF, K.NAMESPACE_REF):
                    e = child
            while e is not None and e.kind in (K.UNEXPOSED_EXPR, K.PAREN_EXPR):
                e = self.only_child(e)
        return e if e is not None and e.kind == K.STRING_LITERAL else None

    def cast(self, e):
        T = self.T
        t = e.type.get_canonical()
        operand = self.operand(e)
        if operand is None:
            return
        ot = operand.type.get_canonical()
        where = self.site(e)
        if where is None:
            return
        if t.kind in self.ints and (ot.kind == T.POINTER or ot.kind in self.arrays or
                                    ot.kind == T.FUNCTIONPROTO) and self.small(t):
            self.pointer_site(e, operand, where, explicit=True, small=t.get_size() < 4)
        elif t.kind in self.ints and ot.kind in self.ints and self.narrow(t) and not self.is_address(e.type) and \
                not self.spelled_builtin(e) and not self.is_address_cast(operand):
            slot = self.declare(e, ("C", where[0], where[1]), "cast", e.type)
            if slot is not None and not self.tmpl:
                self.add("F", slot, self.value(operand))
        elif t.kind == T.POINTER and ot.kind in self.ints and self.small(ot) and not self.is_constant(operand):
            self.integer_site(e, operand, where, explicit=True)
        elif t.kind == T.POINTER and (ot.kind == T.POINTER or ot.kind in self.arrays):
            base, depth = self.strip(t)
            if not self.narrow(base):
                return
            slot = ("C", where[0], where[1], depth)
            source = self.pv(operand)
            raw = self.raw(operand, depth)
            self.declare(e, ("C", where[0], where[1]), "cast", e.type, raw)
            if not raw and not self.tmpl:
                if ot.kind in self.arrays:
                    found = self.loc(self.inner(operand))
                    source = (found[0], found[1] + 1) if found else None
                    st = ot.element_type.get_canonical()
                else:
                    st = ot.get_pointee().get_canonical()
                self.join(slot[:3], 1, t.get_pointee().get_canonical(), source, st)

    def raw(self, operand, depth):
        """Why the storage a pointer cast reads cannot be retyped: it is not an integer's or an address's."""
        T = self.T
        t = operand.type.get_canonical()
        for _ in range(depth):
            if t.kind == T.POINTER:
                t = t.get_pointee().get_canonical()
            elif t.kind in self.arrays:
                t = t.element_type.get_canonical()
            else:
                return "a raw read"
        if t.kind in self.ints and t.get_size() * 8 in (32, self.width):
            return ""
        if t.kind == T.POINTER:
            return ""
        inner = self.inner(operand)
        if inner.kind == self.K.BINARY_OPERATOR:
            return "a raw offset's read"
        return "a raw read"

    def implicit(self, e, child):
        T = self.T
        t = e.type.get_canonical()
        ct = child.type.get_canonical()
        if t.kind in self.ints and ct.kind == T.POINTER and self.small(t):
            where = self.site(e)
            if where is not None:
                self.pointer_site(e, child, where, explicit=False, small=t.get_size() < 4)
        elif t.kind == T.POINTER and ct.kind in self.ints and self.small(ct) and not self.is_constant(child):
            where = self.site(e)
            if where is not None:
                self.integer_site(e, child, where, explicit=False)

    def operand_span(self, operand):
        """(kind, original, begin, end) of an operand's text where an insertion can wrap it, or a reason."""
        K = self.K
        e = operand
        for _ in range(32):
            span = self.span(e.extent.start, e.extent.end)
            if not isinstance(span, str):
                return span
            if e.kind in (K.PAREN_EXPR, K.UNEXPOSED_EXPR):
                inner = self.only_child(e)
                if inner is None:
                    return span
                e = inner
                continue
            return span
        return "in a macro"

    def pointer_site(self, e, operand, where, explicit, small):
        """A pointer converted to an integer narrower than the host's pointer."""
        signed = e.type.get_canonical().kind in self.signed
        reason = ""
        type_span = None
        if explicit:
            type_span = self.cast_type_span(e)
        operand_span = self.operand_span(operand)
        if isinstance(operand_span, str):
            reason = operand_span
        elif self.tmpl or operand_span[0] != "decomp":
            reason = self.reason_at(operand_span[0], operand_span[1]) or "in the port's own files"
        if isinstance(type_span, str) or type_span is None:
            type_span = None
        elif type_span[0] != "decomp" or type_span[1] != (operand_span[1] if not isinstance(operand_span, str)
                                                            else None):
            type_span = None
        line = self.point(e.extent.start)
        ref = self.reference_cast(e, operand) if explicit and self.cxx else None
        self.add("P", where, explicit, small, signed, type_span[1:] if type_span else None,
                 operand_span[1:] if not reason else None, reason,
                 (line[1], line[2]) if line else where, ref)

    def reference_cast(self, e, operand):
        """Of a cast to a reference, (u32 &)p, which reads the pointer's own storage: (original, offset) where the
        cast begins, or None where that is not in the original's text, and its integer type's spelling. None for a
        cast of the value."""
        file, start, spelled = self.at(e.extent.start)
        op_file, op_start, _ = self.at(operand.extent.start)
        if file is None or op_file != file or op_start < start or b"&" not in self.ctx.data(file)[start:op_start]:
            return None
        begin = self.origin(file, start) if spelled else None
        return (begin[1:] if begin else None, e.type.spelling.rstrip(" &"))

    def integer_site(self, e, operand, where, explicit):
        """A narrow integer converted to a pointer."""
        signed = operand.type.get_canonical().kind in self.signed
        operand_span = self.operand_span(operand)
        reason = ""
        if isinstance(operand_span, str):
            reason = operand_span
        elif self.tmpl or operand_span[0] != "decomp":
            reason = self.reason_at(operand_span[0], operand_span[1]) or "in the port's own files"
        self.add("I", where, explicit, signed, self.value(operand), operand_span[1:] if not reason else None,
                 reason, where)

    def cast_type_span(self, e):
        """(kind, original, begin, end) of the integer type a cast spells, or a reason."""
        K = self.K
        base = self.sugar_base(e.type)
        if base.kind == self.T.TYPEDEF:
            usr = base.get_declaration().get_usr()
            name = base.get_declaration().spelling.encode()
            for child in e.get_children():
                if child.kind == K.TYPE_REF and child.referenced is not None and child.referenced.get_usr() == usr:
                    return self.span(child.extent.start, child.extent.end, name)
            return "no type name to edit"
        file, start, spelled = self.at(e.extent.start)
        operand = self.operand(e)
        if file is None or not spelled or operand is None:
            return "in a macro"
        op_file, op_start, op_spelled = self.at(operand.extent.start)
        if op_file != file or not op_spelled:
            return "in a macro"
        data = self.ctx.data(file)
        region = data[start:op_start]
        runs = list(_BUILTIN_RUN.finditer(region))
        if not runs:
            return "no type name to edit"
        run = runs[-1]
        text = run.group(0).rstrip()
        begin = start + run.start()
        first = self.origin(file, begin)
        last = self.origin(file, begin + len(text))
        if first is None or last is None:
            return "in an override's text"
        return first[0], first[1], first[2], last[2]


# The solve


class _Sets:
    def __init__(self):
        self.parent = {}

    def find(self, x):
        parent = self.parent
        root = x
        while parent.get(root, root) != root:
            root = parent[root]
        while parent.get(x, x) != root:
            parent[x], x = root, parent[x]
        return root

    def union(self, a, b):
        a, b = self.find(a), self.find(b)
        if a != b:
            if b < a:
                a, b = b, a
            self.parent[b] = a


class Result:
    # The report's sections: each list's name and title. 'left' is the one the summary line counts.
    SECTIONS = (("left", "sites left without an edit"), ("raw", "address slots read raw (step 8)"),
                ("narrowed", "pointer casts narrowed into a narrow slot"),
                ("from32", "addresses made from 32 bits"),
                ("beside", "names declared beside an address slot, widened with it"))

    def __init__(self):
        self.edits = {}  # original's path: [(begin, end, bytes)]
        self.counts = {}
        self.left = []  # (file, offset, reason)
        self.raw = []  # (file, offset, reason)
        self.narrowed = []  # (file, offset, where it goes)
        self.from32 = []  # (file, offset)
        self.beside = []  # (file, offset, name)


def solve(facts, conf):
    """The edits and the report from every unit's facts."""
    unsigned, signed_name = conf["unsigned"], conf["signed"]
    families = _Sets()
    for fact in facts:
        if fact[0] == "V":
            families.union(fact[1], fact[2])

    def canon(slot):
        if slot is None:
            return None
        if slot[0] in ("P", "R"):
            return (slot[0], families.find(slot[1])) + slot[2:]
        return slot

    def canon_value(v):
        if v is None:
            return None
        if v[0] == "R":
            return ("R", canon(v[1]))
        if v[0] == "A":
            return ("A", tuple(canon_value(x) for x in v[1]))
        if v[0] == "S":
            return ("S", canon_value(v[1]), canon_value(v[2]))
        return v

    records = {}
    spans = {}
    defined = set()
    taken = set()
    flows = []
    sinks = []
    joins = []
    seeds = []
    pointer_declared = set()
    pointer_sites = []
    integer_sites = []
    left = []
    hidden = set()
    visible = {}
    for fact in facts:
        kind = fact[0]
        if kind == "D":
            slot = canon(fact[1])
            records.setdefault(slot, set()).add(fact[2:])
            if fact[4] != fact[5]:
                spans.setdefault((fact[3], fact[4], fact[5]), set()).add(slot)
        elif kind == "F":
            flows.append((canon(fact[1]), canon_value(fact[2])))
        elif kind == "N":
            sinks.append(canon_value(fact[1]))
        elif kind == "J":
            joins.append((canon(fact[1]), canon(fact[2])))
        elif kind == "Q":
            seeds.append(canon(fact[1]))
        elif kind == "PTR":
            pointer_declared.add(canon(fact[1]))
        elif kind == "DEF":
            defined.add(families.find(fact[1]))
        elif kind == "T":
            taken.add(families.find(fact[1]))
        elif kind == "P":
            pointer_sites.append(fact)
        elif kind == "I":
            integer_sites.append(fact[:4] + (canon_value(fact[4]),) + fact[5:])
        elif kind == "X":
            left.append(fact[1:])
        elif kind == "HID":
            hidden.add((fact[1], fact[2]))
        elif kind == "VIS":
            known = visible.get((fact[1], fact[2]))
            visible[(fact[1], fact[2])] = fact[3] if known is None else max(known, fact[3])

    # A slot one declaration types as a narrow integer and another as a pointer, as where one unit defines a global as
    # a u32 and another declares it extern as a pointer, holds an address: the second unit's stores write a pointer's
    # bytes into it.
    declared_pointers = sorted(slot for slot in pointer_declared if slot in records)

    # A pointer cast that stays narrow (to a small type, or in a macro's text) gives a narrow value.
    stuck = {f[1] for f in pointer_sites if f[3] or f[7] or f[6] is None or (f[2] and f[5] is None)}

    def addresses(beside):
        """The slots' classes and the classes that hold addresses. With beside, the names one specifier declares
        are one class, as their one edit retypes them all."""
        classes = _Sets()
        for a, b in joins:
            classes.union(a, b)
        for slots in (spans.values() if beside else ()):
            first = min(slots)
            for slot in slots:
                classes.union(first, slot)
        members = {}
        for slot in set(records) | {s for pair in joins for s in pair} | set(seeds) | \
                {f[0] for f in flows if f[0] is not None}:
            members.setdefault(classes.find(slot), set()).add(slot)

        def slot_reason(slot):
            found = records.get(slot)
            if not found:
                return "declared outside the decompilation"
            for record in found:
                if record[6]:
                    return record[6]
            if slot[0] in ("P", "R"):
                if slot[1] in taken:
                    return "its function's address is taken"
                if slot[1] not in defined:
                    return "its function is defined outside the decompilation"
            if any(record[0] == "ext" for record in found) and slot[1] not in defined:
                return "defined outside the decompilation"
            return ""

        reasons = {}

        def class_reason(root):
            if root not in reasons:
                reason = ""
                for slot in sorted(members.get(root, (root,))):
                    reason = slot_reason(slot)
                    if reason:
                        break
                reasons[root] = reason
            return reasons[root]

        def unseen(root):
            """Some of the class's uses are outside what the walk reads: an SDK's or another library's storage, or a
            union's, which its other members read."""
            return class_reason(root) in UNSEEN

        # An address reaches a class: a pointer cast to an integer, a read of an address type's integer, or a narrow
        # view of wide storage flows into it, or an integer cast to a pointer reads it. A blocked class records why it
        # was wanted and passes nothing on.
        reached = {}
        blocked = {}

        def reach(slot, why):
            if slot is None:
                return False
            root = classes.find(slot)
            if root in reached or root in blocked:
                return False
            if class_reason(root):
                blocked[root] = why
                return False
            reached[root] = why
            return True

        def carries(v):
            if v is None:
                return False
            kind = v[0]
            if kind == "P":
                return v[1] not in stuck
            if kind == "W":
                return True
            if kind == "R":
                return classes.find(v[1]) in reached
            if kind == "A":
                return any(carries(x) for x in v[1])
            if kind == "S":
                return carries(v[1]) and not carries(v[2])
            return False

        def roots(v):
            if v is None:
                return []
            if v[0] == "R":
                return [v[1]]
            if v[0] == "A":
                return [r for x in v[1] for r in roots(x)]
            if v[0] == "S":
                return roots(v[1])
            return []

        def spread():
            changed = True
            while changed:
                changed = False
                for dest, v in flows:
                    if dest is not None and carries(v) and reach(dest, "given an address"):
                        changed = True

        for slot in seeds:
            reach(slot, "an address's storage")
        for slot in declared_pointers:
            reach(slot, "declared elsewhere as a pointer")
        spread()
        # An integer cast to a pointer holds an address that may come by a way the walk does not see (a raw write,
        # another declaration of the name): when no term of it is reached, every term is.
        for site in sorted(integer_sites, key=lambda f: f[1]):
            if not carries(site[4]):
                for slot in roots(site[4]):
                    reach(slot, "read as an address")
        spread()

        # A class is used as an address: an integer cast to a pointer reads it, it flows into an integer of the
        # pointer's width or into a class used so, it is a narrow view of wide storage, or some of its uses are
        # unseen. Of an integer cast to a pointer that is a sum, the terms an address reaches are the address and
        # the others its offsets.
        used = set()
        work = []

        def use(slot):
            root = classes.find(slot)
            if root not in used:
                used.add(root)
                work.append(root)

        for slot in seeds + declared_pointers:
            use(slot)
        for v in sinks:
            for slot in roots(v):
                use(slot)
        for site in integer_sites:
            terms = roots(site[4])
            live = [slot for slot in terms if classes.find(slot) in reached or classes.find(slot) in blocked]
            for slot in live or terms:
                use(slot)
        for root in list(reached) + list(blocked):
            if unseen(root):
                use(root)
        into = {}
        for dest, v in flows:
            if dest is not None:
                into.setdefault(classes.find(dest), []).extend(roots(v))
        while work:
            root = work.pop()
            # A slot the pass cannot retype holds 32 bits whatever flows into it: widening its sources gains nothing.
            if not class_reason(root):
                for slot in into.get(root, ()):
                    use(slot)

        address = {root for root in reached if root in used}
        wanted = {root: why for root, why in blocked.items() if root in used}

        def is_address(v):
            if v is None:
                return False
            kind = v[0]
            if kind == "P":
                return v[1] not in stuck
            if kind == "W":
                return True
            if kind == "R":
                return classes.find(v[1]) in address
            if kind == "A":
                return any(is_address(x) for x in v[1])
            if kind == "S":
                return is_address(v[1]) and not is_address(v[2])
            return False

        return classes, members, address, wanted, class_reason, is_address, reached

    classes, members, address, wanted, class_reason, is_address, reached = addresses(True)
    # The names a shared specifier widens that are not addresses by themselves.
    shared = [(span, slots) for span, slots in spans.items() if len(slots) > 1]
    beside = []
    if shared:
        alone_classes, _, alone_address, _, _, _, _ = addresses(False)
        for (path, begin, _), slots in sorted(shared):
            if classes.find(min(slots)) not in address:
                continue
            for slot in sorted(slots):
                if alone_classes.find(slot) not in alone_address:
                    for record in sorted(records.get(slot, ())):
                        if record[1] == path and record[2] == begin:
                            beside.append((path, begin, record[4]))

    def spell(name, signed, path, offset):
        """The type's name where each unit that reads the file has declared it before offset there, else the
        compiler's."""
        if (path, name) in hidden or visible.get((path, name), -1) >= offset:
            return BUILTIN[signed]
        return name

    result = Result()
    result.beside = beside
    edits = {}

    def edit(path, begin, end, text, kind):
        edits.setdefault(path, {}).setdefault((begin, end), []).append((text.encode(), kind))

    def name_of(signed, path, offset):
        name = spell(signed_name if signed else unsigned, signed, path, offset)
        if name in BUILTIN.values():
            result.counts["type names spelled as the compiler's"] = \
                result.counts.get("type names spelled as the compiler's", 0) + 1
        return name

    retyped = set()
    for root in sorted(address):
        for slot in sorted(members.get(root, (root,))):
            for record in sorted(records.get(slot, ())):
                kind, path, begin, end, _, signed, _ = record
                if (path, begin, end) in retyped:
                    continue
                retyped.add((path, begin, end))
                edit(path, begin, end, name_of(signed, path, begin), "declarations retyped")

    narrowing = {}
    for dest, v in flows:
        if v is not None and v[0] == "P" and v[1] not in stuck and (dest is None or classes.find(dest) not in address):
            if dest is None:
                narrowing[v[1]] = "an SDK's, a variadic or an unknown callee's argument"
            elif classes.find(dest) in wanted:
                narrowing[v[1]] = "a slot it cannot retype"
            else:
                narrowing.setdefault(v[1], "a slot never used as an address")
    for fact in sorted(pointer_sites, key=lambda f: (f[1], f[8])):
        _, where, explicit, small, signed, type_span, operand_span, reason, line, ref = fact
        if reason or operand_span is None:
            result.left.append((line[0], line[1], f"a pointer cast to an integer, {reason or 'in a macro'}"))
            continue
        # A cast to a reference reads the pointer's storage: it widens with the type it spells, and narrows from it.
        if ref is not None and (small or type_span is None or ref[0] is None or ref[0][0] != type_span[0]):
            result.left.append((line[0], line[1], "a pointer's storage read as a smaller integer" if small else
                                "a cast to a reference it cannot respell"))
            continue
        path, begin, end = operand_span
        narrow = small or where in narrowing
        if not explicit:
            edit(path, begin, begin, f"({name_of(False, path, begin)})(", "implicit conversions made explicit")
            edit(path, end, end, ")", "implicit conversions made explicit")
            continue
        if ref is not None and narrow:
            t_path, t_begin, t_end = type_span
            edit(t_path, ref[0][1], ref[0][1], f"({ref[1]})", "pointer casts narrowed explicitly")
            edit(t_path, t_begin, t_end, name_of(signed, t_path, t_begin), "pointer casts respelled")
            result.narrowed.append((line[0], line[1], narrowing.get(where, "a cast it cannot respell")))
            continue
        if narrow or type_span is None:
            edit(path, begin, begin, f"({name_of(False, path, begin)})", "pointer casts narrowed explicitly")
            if not small:
                result.narrowed.append((line[0], line[1], narrowing.get(where, "a cast it cannot respell")))
            continue
        t_path, t_begin, t_end = type_span
        edit(t_path, t_begin, t_end, name_of(signed, t_path, t_begin), "pointer casts respelled")

    for fact in sorted(integer_sites, key=lambda f: f[1]):
        _, where, explicit, signed, v, operand_span, reason, line = fact
        if is_address(v) and explicit:
            continue
        if reason or operand_span is None:
            result.left.append((line[0], line[1], f"an integer cast to a pointer, {reason or 'in a macro'}"))
            continue
        path, begin, end = operand_span
        if explicit:
            edit(path, begin, begin, f"({name_of(signed, path, begin)})", "addresses from 32 bits")
            result.from32.append((line[0], line[1]))
        else:
            cast = "" if is_address(v) else f"({name_of(signed, path, begin)})"
            edit(path, begin, begin, f"(void *){cast}(", "implicit conversions made explicit")
            edit(path, end, end, ")", "implicit conversions made explicit")
            if cast:
                result.from32.append((line[0], line[1]))

    for root, why in sorted(wanted.items(), key=lambda item: str(item[0])):
        reason = class_reason(root)
        for slot in sorted(members.get(root, (root,))):
            for record in sorted(records.get(slot, ())):
                target = result.raw if "raw" in reason else result.left
                target.append((record[1], record[2], f"an address slot left narrow ({why}): {reason}"))
                break
            else:
                continue
            break

    for file, offset, reason in left:
        result.left.append((file, offset, reason))

    for path, by_span in edits.items():
        chosen = []
        for (begin, end), options in sorted(by_span.items()):
            texts = {text for text, _ in options}
            if len(texts) > 1 and begin != end:
                result.left.append((path, begin, "two edits disagree"))
                continue
            for text, kind in (options if begin == end else options[:1]):
                if chosen and begin < chosen[-1][1]:
                    result.left.append((path, begin, "two edits overlap"))
                    break
                chosen.append((begin, end, text))
                result.counts[kind] = result.counts.get(kind, 0) + 1
                if begin != end:
                    break
            # inserts at one point: each site's own, in order
        result.edits[path] = _dedupe_inserts(chosen)
    return result


def _dedupe_inserts(edits):
    """Identical inserts at one point from one site seen twice (a macro's argument used twice) kept once."""
    out = []
    seen = set()
    for edit in edits:
        if edit in seen and edit[0] == edit[1]:
            continue
        seen.add(edit)
        out.append(edit)
    return out
