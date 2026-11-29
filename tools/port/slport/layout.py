# SPDX-License-Identifier: GPL-3.0-or-later
"""The layout rewrite pass: where the decompilation reads a structure at a raw offset, `(u8 *)p + 0x34`, it names
the field the console's layout puts there, `(u8 *)p + __builtin_offsetof(T, m_field)`, so the host's compiler places
it wherever the host's layout does. A host's layout differs from the console's when its pointers are wider and, on
any host, wherever the console's compiler put a class's vtable pointer elsewhere: CodeWarrior puts it among the
members of the first class in a hierarchy that declares a virtual function, where that class declares its first one,
where the Itanium and Microsoft ABIs put it first. The console's layout is modeled here, from the declarations, by
CodeWarrior's rules for the GameCube and Wii. A size in the console's bytes of a whole number of records, given to an
allocator, becomes sizeof; one given to any other function is listed, and so is an array of them given to an
allocator of more than one argument.

Every definition of static storage whose type is an aggregate, an array or a record, of at least
`aggregate_alignment` bytes on the host as the decompilation declares it, before host64 widens it, and aligned below
that, is aligned to it, as GCC aligns such data on x86-64 and Clang does not: the console's linker placed the game's
buffers at 32 bytes, and its code may hand them to what needs that, as a disc read's DMA does. A variable aligned by an
attribute of its own keeps it, as GCC keeps it. The attribute goes just past the variable's declarator, where it
aligns that variable alone; a declaration spelled by a macro is listed.

Each cast in a function's body of a variable's address, or of an array that decays to it, to a pointer to a type
larger than the variable is listed: on the host it reads past the variable, where the console's linker had placed its
neighbors. One `in_bounds` names, which a review found stays in the variable, is listed apart; the others, and an
entry that names no cast, are the faults rewrite --faults fails on.

An offset inside a scalar field, at the vtable pointer, in padding or beyond the record stays as it is and is
listed: no name says on the host what it says on the console, so the decompilation's text is what to fix.

The walk records facts by the original files' offsets: each structure a site reads, its bases, its fields and
where it declares its first virtual function, and each site. The solve lays each structure out as the console does
and finds, for each site, the field at its offset.
"""

import os
import re

from .decomp import Error

NAME = "layout"
VERSION = 2
# allocators: the port's own, beside C++'s and CodeWarrior's runtime ones: a size one is given in the console's bytes of
# the whole record its result is cast to a pointer to is that record's size. aggregate_alignment: the size in the host's
# bytes from which an aggregate of static storage is aligned to it, as GCC aligns them; 0 turns the rule off.
# in_bounds: the casts of a variable's address to a larger type that a review found stay in the variable's bytes, each
# '<file> <function> <variable>', the file from the decompilation's root.
DEFAULTS = {"allocators": [], "aggregate_alignment": 32, "in_bounds": []}
# The keys only the solve reads, which a parse's facts do not depend on.
SOLVE_KEYS = ("in_bounds",)
_ALLOCATORS = ("operator new", "operator new[]", "__construct_new_array", "malloc", "calloc", "realloc")
CHECKED = ()
CHECK_FLAGS = []

_INT = re.compile(rb"\s*(0[xX][0-9a-fA-F]+|0[0-7]*|[1-9][0-9]*)[uUlL]*\s*")
_TOKEN = re.compile(rb"(0[xX][0-9a-fA-F]+|0[0-7]*|[1-9][0-9]*)[uUlL]*\b")
# The tokens that end a variable's declarator: its initializer's, an attribute's or an asm label's.
_DECLARATOR_ENDS = ("=", "{", ",", ";", "__attribute__", "asm", "__asm", "__asm__")
_ALIGNED = re.compile(rb"aligned\s*\(\s*(0[xX][0-9a-fA-F]+|[0-9]+)\s*\)")


def config(table):
    out = dict(DEFAULTS)
    out.update(table or {})
    for entry in out["in_bounds"]:
        if len(entry.split()) != 3:
            raise Error(f"port.toml: rewrite.layout.in_bounds entry {entry!r} is not '<file> <function> <variable>'")
    return out


class Walk:
    """The facts of the raw offsets a parse holds, into ctx's buckets by each declaration's file."""

    def __init__(self, ctx):
        self.ctx = ctx
        ci = ctx.ci
        self.ci = ci
        K = ci.CursorKind
        T = ci.TypeKind
        self.K = K
        self.T = T
        self.bytes = {T.CHAR_S, T.CHAR_U, T.SCHAR, T.UCHAR, T.VOID}
        self.ints = {T.INT, T.UINT, T.LONG, T.ULONG, T.SHORT, T.USHORT, T.SCHAR, T.UCHAR, T.CHAR_S, T.CHAR_U,
                     T.LONGLONG, T.ULONGLONG, T.BOOL, T.CHAR16, T.CHAR32, T.INT128, T.UINT128}
        self.floats = {T.FLOAT, T.DOUBLE, T.LONGDOUBLE, T.HALF, T.FLOAT16}
        self.pointers = {T.POINTER, T.LVALUEREFERENCE, T.RVALUEREFERENCE, T.BLOCKPOINTER, T.NULLPTR,
                         T.OBJCOBJECTPOINTER}
        self.functions = {K.FUNCTION_DECL, K.CXX_METHOD, K.CONSTRUCTOR, K.DESTRUCTOR, K.CONVERSION_FUNCTION,
                          K.FUNCTION_TEMPLATE}
        self.records = {K.STRUCT_DECL, K.CLASS_DECL, K.UNION_DECL}
        self.templates = {K.CLASS_TEMPLATE, K.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION}
        self.casts = {K.CSTYLE_CAST_EXPR, K.CXX_STATIC_CAST_EXPR, K.CXX_REINTERPRET_CAST_EXPR,
                      K.CXX_FUNCTIONAL_CAST_EXPR, K.CXX_CONST_CAST_EXPR}
        self.add_op = ci.BinaryOperator.Add
        self.cxx = ctx.language == "c++"
        self.storage = ci.StorageClass
        self.rule = ctx.config["aggregate_alignment"]
        self.attribute = f"__attribute__((aligned({self.rule})))".encode()
        self.null = ctx.lib.clang_getNullCursor()
        self.facts = None
        self.tmpl = False
        self.function = None  # the function whose body the walk is in
        self.emitted = {}

    # places

    def at(self, location):
        ctx = self.ctx
        file, offset = ctx.file_location(location)
        if file is None:
            return None, 0, False
        spelled = ctx.spelling_location(location) == (file, offset)
        return ctx.name(file), offset, spelled

    def span(self, cursor):
        """(original, begin, end, text) of a cursor's text where it is spelled in one file and maps to the
        original; else a reason."""
        a_file, a, a_ok = self.at(cursor.extent.start)
        b_file, b, b_ok = self.at(cursor.extent.end)
        if a_file is None or a_file != b_file or not (a_ok and b_ok) or b <= a:
            return "in a macro"
        first = self.ctx.origin(a_file, a)
        last = self.ctx.origin(b_file, b)
        if first is None or last is None:
            return "in an override's text"
        if first[0] != "decomp":
            return "in the port's text"
        return first[1], first[2], last[2], self.ctx.data(a_file)[a:b]

    def site(self, cursor):
        file, offset, _ = self.at(cursor.extent.start)
        if file is None:
            return None
        found = self.ctx.origin(file, offset)
        if found is None:
            return None
        return found[1], found[2]

    # types

    def inner(self, e):
        """e under its parentheses and implicit conversions."""
        K = self.K
        for _ in range(64):
            if e.kind in (K.PAREN_EXPR, K.UNEXPOSED_EXPR):
                children = list(e.get_children())
                if len(children) != 1:
                    return e
                e = children[0]
            else:
                return e
        return e

    def operand(self, cast):
        """A cast's operand: its last expression child."""
        found = None
        for child in cast.get_children():
            if child.kind.is_expression():
                found = child
        return found

    def literal(self, e):
        """(value, cursor) of an integer literal under parentheses, or None."""
        e = self.inner(e)
        if e.kind != self.K.INTEGER_LITERAL:
            return None
        span = self.span(e)
        if isinstance(span, str):
            # Spelled in a macro: its value where the macro spells it, for the report.
            file, offset = self.ctx.spelling_location(e.extent.start)
            data = self.ctx.data(self.ctx.name(file)) if file is not None else None
            match = _TOKEN.match(data, offset) if data else None
            return (int(match.group(1).decode(), 0), e) if match else None
        match = _INT.fullmatch(span[3])
        if match is None:
            return None
        return int(match.group(1).decode(), 0), e

    def record_of(self, t):
        """The canonical record type a pointer type points at, or None."""
        t = t.get_canonical()
        if t.kind != self.T.POINTER:
            return None
        p = t.get_pointee().get_canonical()
        if p.kind != self.T.RECORD:
            return None
        return p

    def definition(self, rt):
        """A record type's definition, or its declaration where it has none: libclang gives a type's first
        declaration, which may be a forward one."""
        decl = rt.get_declaration()
        found = decl.get_definition()
        return found if found is not None else decl

    def key(self, rt):
        """A record's key: its USR and the place of its definition, since two units' C structures may share a tag."""
        decl = self.definition(rt)
        usr = decl.get_usr()
        if not usr:
            return None
        place = self.site(decl)
        return f"{usr}@{place[0]}:{place[1]}" if place else usr

    def spelling(self, rt, written=None):
        """How a record's type is spelled in offsetof, or '' where it has no name."""
        decl = self.definition(rt)
        if decl.is_anonymous() or not decl.spelling:
            if written is not None:
                w = written.get_pointee() if written.kind == self.T.POINTER else written
                if w.kind in (self.T.TYPEDEF, self.T.ELABORATED) and "(" not in w.spelling:
                    text = w.spelling.replace("const ", "").replace("volatile ", "").strip()
                    return text
            return ""
        text = decl.type.get_canonical().spelling
        if "(unnamed" in text or "(anonymous" in text or "(lambda" in text:
            return ""
        return text

    def describe(self, t, depth=0):
        """The console's description of a type: ('s', size, align), ('a', element, count), ('r', key) or
        ('u', why)."""
        T = self.T
        t = t.get_canonical()
        k = t.kind
        if depth > 32:
            return ("u", "nested too deep")
        if k in self.pointers:
            return ("s", 4, 4)
        if k == T.MEMBERPOINTER:
            pointee = t.get_pointee().get_canonical()
            return ("s", 12, 4) if pointee.kind in (T.FUNCTIONPROTO, T.FUNCTIONNOPROTO) else ("s", 4, 4)
        if k in (T.LONG, T.ULONG):
            return ("s", 4, 4)
        if k == T.LONGDOUBLE:
            return ("s", 8, 8)
        if k == T.ENUM:
            size = t.get_size()
            return ("s", size, size) if size in (1, 2, 4, 8) else ("u", "an enumeration")
        if k in self.ints or k in self.floats:
            size = t.get_size()
            if size <= 0:
                return ("u", t.spelling)
            return ("s", size, min(size, 8))
        if k == T.WCHAR:
            return ("u", "wchar_t")
        if k == T.CONSTANTARRAY:
            element = self.describe(t.element_type, depth + 1)
            return ("a", element, t.element_count)
        if k == T.RECORD:
            key = self.emit(t, depth + 1)
            return ("r", key) if key else ("u", t.spelling)
        return ("u", t.spelling or str(k))

    def emit(self, rt, depth=0):
        """A record's fact, once a walk, and the records it holds: ('REC', key, spelling, union, bases, virtual,
        packed, align, fields, complete); a base is (key, virtual), a field (name, description, bit width, align)."""
        key = self.key(rt)
        if key is None:
            return None
        if key in self.emitted:
            return key
        self.emitted[key] = True
        K = self.K
        decl = self.definition(rt)
        complete = rt.get_size() >= 0
        union = decl.kind == K.UNION_DECL
        bases = []
        virtual = False
        packed = False
        align = 0
        first_virtual = None
        if complete:
            for child in decl.get_children():
                k = child.kind
                if k == K.CXX_BASE_SPECIFIER:
                    bt = child.type.get_canonical()
                    bkey = self.emit(bt, depth + 1) if bt.kind == self.T.RECORD else None
                    bases.append((bkey, bool(child.is_virtual_base())))
                elif k in (K.CXX_METHOD, K.DESTRUCTOR) and child.is_virtual_method():
                    if not virtual:
                        first_virtual = self.ctx.file_location(child.extent.start)
                    virtual = True
                elif k == K.PACKED_ATTR:
                    packed = True
                elif k == K.ALIGNED_ATTR:
                    align = max(align, self.aligned(child))
        fields = []
        before = 0  # the fields declared before the first virtual function, where the console puts the vtable pointer
        if complete:
            for field in rt.get_fields():
                if first_virtual is not None and self.ctx.file_location(field.extent.start) < first_virtual:
                    before += 1
                width = field.get_bitfield_width() if field.is_bitfield() else -1
                falign = 0
                for child in field.get_children():
                    if child.kind == K.ALIGNED_ATTR:
                        falign = max(falign, self.aligned(child))
                    elif child.kind == K.PACKED_ATTR:
                        falign = -1
                name = field.spelling
                if not name or "(" in name:
                    name = ""
                fields.append((name, self.describe(field.type, depth + 1), width, falign))
        self.facts.append(("REC", key, self.spelling(rt), union, tuple(bases), virtual, packed, align,
                           tuple(fields), complete, before))
        return key

    def aligned(self, attr):
        span = self.span(attr)
        text = span[3] if not isinstance(span, str) else b""
        if not text:
            file, a, _ = self.at(attr.extent.start)
            _, b, _ = self.at(attr.extent.end)
            if file is not None and b > a:
                text = self.ctx.data(file)[max(0, a - 64):b + 64]
        match = _ALIGNED.search(text) or re.search(rb"\(\s*(0[xX][0-9a-fA-F]+|[0-9]+)\s*\)", text)
        return int(match.group(1).decode(), 0) if match else 0

    # sites

    def raw_base(self, e):
        """(record type, written pointer type) when e is a cast of a pointer to a record into a byte pointer, or an
        integer; with the kind of cast: 'bytes', 'int' or ''."""
        e = self.inner(e)
        if e.kind not in self.casts:
            return None
        operand = self.operand(e)
        if operand is None:
            return None
        rt = self.record_of(operand.type)
        if rt is None:
            return None
        t = e.type.get_canonical()
        if t.kind == self.T.POINTER and t.get_pointee().get_canonical().kind in self.bytes:
            return rt, operand.type, "bytes"
        if t.kind in self.ints and t.get_size() >= 4:
            return rt, operand.type, "int"
        return None

    def binary(self, e):
        children = list(e.get_children())
        if len(children) != 2:
            return
        try:
            op = e.binary_operator
        except Exception:
            return
        if op != self.add_op:
            return
        for base_side, lit_side in ((0, 1), (1, 0)):
            found = self.raw_base(children[base_side])
            lit = self.literal(children[lit_side])
            if found is None or lit is None:
                continue
            rt, written, form = found
            if rt.get_size() < 0:
                self.add_site(e, lit, None, rt.spelling, "an incomplete record")
                return
            key = self.emit(rt)
            self.add_site(e, lit, key, self.spelling(rt, written), form)
            return

    def subscript(self, e):
        children = list(e.get_children())
        if len(children) != 2:
            return
        base = self.inner(children[0])
        lit = self.literal(children[1])
        if lit is None or base.kind not in self.casts:
            return
        operand = self.operand(base)
        if operand is None:
            return
        rt = self.record_of(operand.type)
        t = base.type.get_canonical()
        if rt is None or t.kind != self.T.POINTER:
            return
        element = t.get_pointee().get_canonical()
        size = element.get_size()
        if size <= 0 or element.kind not in self.ints | self.floats | self.pointers | {self.T.ENUM}:
            return
        if element.kind in self.pointers:
            return self.add_site(e, lit, None, rt.spelling, "an index of pointers")
        if rt.get_size() < 0:
            return self.add_site(e, lit, None, rt.spelling, "an incomplete record")
        key = self.emit(rt)
        self.add_site(e, lit, key, self.spelling(rt, operand.type), "index", size)

    def add_site(self, e, lit, key, spelling, form, scale=1):
        value, cursor = lit
        span = self.span(cursor)
        where = self.site(e)
        if where is None:
            return
        if isinstance(span, str):
            self.facts.append(("SITE", where[0], where[1], None, None, key, spelling, form, value * scale, scale,
                               span, self.tmpl))
        else:
            self.facts.append(("SITE", where[0], where[1], span[1], span[2], key, spelling, form, value * scale,
                               scale, span[3].decode("latin-1"), self.tmpl))

    def sized(self, e):
        """A call whose result is cast to a pointer to a record, an integer literal among its arguments: the size an
        allocation of the console's bytes may spell."""
        operand = self.operand(e)
        if operand is None:
            return
        rt = self.record_of(e.type)
        call = self.inner(operand)
        if rt is None or call.kind != self.K.CALL_EXPR or rt.get_size() < 0:
            return
        where = self.site(e)
        if where is None:
            return
        key = None
        arguments = list(call.get_arguments())
        for argument in arguments:
            lit = self.literal(argument)
            if lit is None or lit[0] < 8:
                continue
            span = self.span(lit[1])
            if isinstance(span, str):
                continue
            key = key or self.emit(rt)
            self.facts.append(("SIZE", where[0], where[1], span[1], span[2], key, self.spelling(rt, e.type),
                               lit[0], call.spelling, len(arguments)))

    def neighbor(self, cast):
        """A cast of a variable's address, or of an array that decays to it, to a pointer to a type larger than the
        variable: the code reads past the variable through it, as CodeWarrior's code reaches the globals its linker
        placed after one from that one's address. The host need not place them there."""
        K, T = self.K, self.T
        t = cast.type.get_canonical()
        if t.kind != T.POINTER:
            return
        size = t.get_pointee().get_canonical().get_size()
        if size <= 0:
            return
        e = self.operand(cast)
        # Through a cast to a pointer to bytes or void on the way, as (T *)(u8 *)&x.
        while e is not None and (e := self.inner(e)).kind in self.casts:
            through = e.type.get_canonical()
            if through.kind != T.POINTER or through.get_pointee().get_canonical().kind not in self.bytes:
                return
            e = self.operand(e)
        if e is None:
            return
        address = e.kind == K.UNARY_OPERATOR
        if address:
            # An address-of, the one unary operator whose result points to its operand's type.
            children = list(e.get_children())
            if len(children) != 1 or e.type.get_canonical().kind != T.POINTER:
                return
            pointee = e.type.get_canonical().get_pointee().get_canonical()
            e = self.inner(children[0])
            if pointee != e.type.get_canonical():
                return
        if e.kind != K.DECL_REF_EXPR or e.referenced is None or e.referenced.kind != K.VAR_DECL:
            return
        variable = e.referenced.type.get_canonical()
        if not address and variable.kind != T.CONSTANTARRAY:
            return  # the value of a pointer, not a variable's address
        own = variable.get_size()
        if own <= 0 or size <= own:
            return
        file, offset, _ = self.at(cast.extent.start)
        where = self.ctx.origin(file, offset) if file is not None else None
        if where is None or where[0] != "decomp":
            return  # an override's text or the port's, which reads as its author writes it
        self.facts.append(("NEIGHBOR", where[1], where[2], e.referenced.spelling, own, t.get_pointee().spelling, size,
                           self.ctx.relative(where[1]).replace(os.sep, "/"), self.qualified(self.function)))

    def qualified(self, cursor):
        """A function's name with its classes' and namespaces', as C++ spells it; an anonymous one's left out."""
        if cursor is None:
            return "?"
        names = []
        while cursor is not None and cursor.kind != self.K.TRANSLATION_UNIT:
            if cursor.spelling and cursor.kind not in (self.K.LINKAGE_SPEC, self.K.UNEXPOSED_DECL):
                names.append(cursor.spelling)
            cursor = cursor.semantic_parent
        return "::".join(reversed(names))

    # static storage

    def defines(self, cursor):
        """Whether a variable's declaration defines it: in C also a tentative definition, which defines the variable
        where its unit has no other, as without -fcommon."""
        if cursor.is_definition():
            return True
        return not self.cxx and cursor.storage_class in (self.storage.NONE, self.storage.STATIC)

    def variable(self, cursor):
        """A definition of static storage of an aggregate the rule aligns: its fact, with the attribute and where it
        goes, or why it cannot go there."""
        if not self.rule or not self.defines(cursor):
            return
        t = cursor.type.get_canonical()
        if t.kind not in (self.T.CONSTANTARRAY, self.T.RECORD):
            return
        # A template's static member whose type the template's arguments give has no size here; its instantiations,
        # which libclang gives as members of the template's specializations, each have their own, as GCC aligns them.
        size = t.get_size()
        if size < self.rule or t.get_align() >= self.rule:
            return
        if any(child.kind == self.K.ALIGNED_ATTR for child in cursor.get_children()):
            return
        file, offset, spelled = self.at(cursor.location)
        if file is None:
            return
        where = self.ctx.origin(file, offset)
        if where is None or where[0] != "decomp":
            return  # the port's own text or an override's, aligned as its author writes it
        # A name a macro's argument spells is in the macro's expansion, which libclang's location says.
        spelled = spelled and cursor.location.offset == offset
        end = found = None
        if self.specialized(cursor.semantic_parent):
            # The template's text, which an attribute would align at every size: the template's own declaration aligns
            # it where its type is the same in each.
            reason = "a template's, which each instantiation sizes"
        elif not spelled or (end := self.declarator_end(cursor, file, offset)) is None:
            reason = "in a macro"
        elif (found := self.ctx.origin(file, end[0])) is None or found[0] != "decomp":
            reason = "in an override's text"
        else:
            reason = None
        if reason is not None:
            self.facts.append(("ALIGN", where[1], where[2], None, None, cursor.spelling, size, reason))
            return
        at, before = end
        if not before:
            text = b" " + self.attribute
        elif self.ctx.data(file)[at - 1:at].isspace():
            text = self.attribute + b" "
        else:
            text = b" " + self.attribute + b" "  # after a name or a bracket, which the attribute would join
        self.facts.append(("ALIGN", where[1], where[2], found[2], text, cursor.spelling, size, None))

    def specialized(self, cursor):
        """Whether a cursor is a specialization of a class template."""
        if cursor is None or cursor.kind not in self.records:
            return False
        found = self.ctx.lib.clang_getSpecializedCursorTemplate(cursor)
        return found is not None and found != self.null

    def declarator_end(self, cursor, file, name):
        """(offset, before) just past a variable's declarator, its name at offset name of file: before where the offset
        is a token's, its initializer's or an attribute's, else at the declaration's end; or None where a macro spells
        the end."""
        # The parentheses and brackets open from the declaration's first token, so that those a declarator opens before
        # its name, as (*name[4])(int, int) does, close before its end.
        depth = 0
        last = None
        for token in cursor.get_tokens():
            token_file, offset = self.ctx.file_location(token.location)
            if token_file is None or self.ctx.name(token_file) != file:
                continue
            text = token.spelling
            if last is not None and depth <= 0 and (text in _DECLARATOR_ENDS or
                                                    (text == "(" and last in (cursor.spelling, "]"))):
                return offset, True
            if text in ("(", "["):
                depth += 1
            elif text in (")", "]"):
                depth -= 1
            if offset >= name:
                last = text
        end_file, end, spelled = self.at(cursor.extent.end)
        if end_file != file or not spelled:
            return None
        return end, False

    # the walk

    def run(self, tu):
        self.top(tu.cursor)

    def top(self, cursor):
        K = self.K
        for child in cursor.get_children():
            k = child.kind
            if k in (K.NAMESPACE, K.LINKAGE_SPEC, K.UNEXPOSED_DECL):
                self.top(child)
                continue
            file, _, _ = self.at(child.location)
            if file is None:
                continue
            facts = self.ctx.bucket(file)
            if facts is None:
                continue
            self.facts = facts
            self.emitted = {}
            self.tmpl = child.kind in self.templates or child.kind == K.FUNCTION_TEMPLATE
            self.declaration(child)

    def declaration(self, cursor):
        K = self.K
        k = cursor.kind
        if k in self.functions:
            if cursor.is_definition():
                saved, function = self.tmpl, self.function
                self.tmpl = self.tmpl or k == K.FUNCTION_TEMPLATE
                self.function = cursor
                for child in cursor.get_children():
                    if child.kind == K.COMPOUND_STMT or (child.kind.is_expression() and k == K.CONSTRUCTOR):
                        self.visit(child)
                self.tmpl, self.function = saved, function
        elif k == K.VAR_DECL:
            self.variable(cursor)
        elif k in self.records or k in self.templates:
            saved = self.tmpl
            self.tmpl = self.tmpl or k in self.templates
            for child in cursor.get_children():
                if child.kind in self.functions or child.kind in self.records or child.kind in self.templates:
                    self.declaration(child)
            self.tmpl = saved
        elif k in (K.NAMESPACE, K.LINKAGE_SPEC, K.UNEXPOSED_DECL):
            for child in cursor.get_children():
                self.declaration(child)

    def visit(self, cursor):
        K = self.K
        stack = [cursor]
        while stack:
            e = stack.pop()
            k = e.kind
            if k == K.BINARY_OPERATOR:
                self.binary(e)
            elif k == K.ARRAY_SUBSCRIPT_EXPR:
                self.subscript(e)
            elif k in self.casts:
                self.sized(e)
                self.neighbor(e)
            elif k == K.VAR_DECL and e.storage_class == self.storage.STATIC:
                self.variable(e)
            elif k in (K.LAMBDA_EXPR,):
                pass
            stack.extend(reversed(list(e.get_children())))


# The solve


def _up(value, align):
    return (value + align - 1) // align * align if align > 1 else value


class _Layouts:
    """Each record's layout on the console, by CodeWarrior's rules: bases in order, each at its whole size, an empty
    one at none; fields in order; the vtable pointer the first base's when it has one, else, in a class that declares
    a virtual function, where among its fields it declares the first."""

    def __init__(self, records):
        self.records = records
        self.done = {}
        self.busy = set()

    def describe(self, d):
        """(size, align) of a description, or a reason."""
        kind = d[0]
        if kind == "s":
            return d[1], d[2]
        if kind == "a":
            found = self.describe(d[1])
            if isinstance(found, str):
                return found
            return found[0] * d[2], found[1]
        if kind == "r":
            found = self.get(d[1])
            if isinstance(found, str):
                return found
            return found["size"], found["align"]
        return f"a field of type {d[1]}"

    def get(self, key):
        """{'size', 'align', 'entries', 'dynamic', 'vptr', 'name', 'own'} or a reason it is not modeled."""
        if key is None:
            return "a base or a field the walk could not name"
        found = self.done.get(key)
        if found is not None:
            return found
        if key in self.busy:
            return "a record that holds itself"
        rec = self.records.get(key)
        if rec is None:
            return "a record the walk did not see"
        self.busy.add(key)
        found = self._lay(rec)
        self.busy.discard(key)
        self.done[key] = found
        return found

    def _lay(self, rec):
        _, key, name, union, bases, virtual, packed, attr_align, fields, complete, before = rec
        if not complete:
            return "an incomplete record"
        entries = []
        offset = 0
        align = 1
        dynamic = False
        vptr = None
        own = set()
        later_dynamic = False
        for i, (bkey, is_virtual) in enumerate(bases):
            if is_virtual:
                return "a virtual base"
            base = self.get(bkey)
            if isinstance(base, str):
                return base
            if base["empty"]:
                entries.append((offset, 0, "base", bkey))
                continue
            offset = _up(offset, base["align"])
            entries.append((offset, base["size"], "base", bkey))
            if base["dynamic"]:
                if i == 0:
                    dynamic = True
                    vptr = base["vptr"] + offset
                else:
                    later_dynamic = True
            offset += base["size"]
            align = max(align, base["align"])
        if virtual and not dynamic and later_dynamic:
            return "a vtable in a base after the first, and virtual functions of its own"
        unit_end = -1  # bit-fields: the end of the storage unit in use, in bits
        bit = 0
        for index, (fname, d, width, falign) in enumerate(fields):
            if virtual and not dynamic and index == before:
                dynamic = True
                offset = _up(max(offset, _up(bit, 8) // 8), 4)
                vptr = offset
                entries.append((offset, 4, "vptr", None))
                offset += 4
                bit = offset * 8
                unit_end = -1
                align = max(align, 4)
            own.add(fname)
            sized = self.describe(d)
            if isinstance(sized, str):
                return sized
            size, falign_natural = sized
            fa = 1 if packed or falign == -1 else max(falign_natural, falign)
            if width >= 0:
                if union:
                    entries.append((0, size, "bits", fname))
                    align = max(align, fa)
                    offset = max(offset, size)
                    continue
                unit_bits = size * 8
                if width == 0:
                    bit = _up(max(bit, offset * 8), unit_bits)
                    offset = bit // 8
                    unit_end = -1
                    continue
                if unit_end < 0 or bit + width > unit_end or (bit // unit_bits) != ((bit + width - 1) // unit_bits):
                    start = max(bit, offset * 8) if unit_end >= 0 else offset * 8
                    if (start // unit_bits) != ((start + width - 1) // unit_bits):
                        start = _up(start, unit_bits)
                    bit = start
                    unit_end = (bit // unit_bits + 1) * unit_bits
                byte = bit // 8
                entries.append((byte - byte % size, size, "bits", fname))
                bit += width
                offset = max(offset, _up(bit, 8) // 8)
                align = max(align, fa)
                continue
            unit_end = -1
            if union:
                entries.append((0, size, "field", (fname, d)))
                offset = max(offset, size)
            else:
                offset = _up(offset, fa)
                entries.append((offset, size, "field", (fname, d)))
                offset += size
                bit = offset * 8
            align = max(align, fa)
        if virtual and not dynamic:
            dynamic = True
            offset = _up(offset, 4)
            vptr = offset
            entries.append((offset, 4, "vptr", None))
            offset += 4
            align = max(align, 4)
        if attr_align:
            align = max(align, attr_align)
        empty = not entries or all(e[1] == 0 for e in entries)
        size = _up(offset, align)
        return {"size": size, "align": align, "entries": entries, "dynamic": dynamic, "vptr": vptr,
                "name": name, "own": own, "empty": empty and not dynamic}

    def resolve(self, key, offset, path=(), shadow=frozenset()):
        """(designator, remainder, note) for the field at a byte offset, or a reason."""
        lay = self.get(key)
        if isinstance(lay, str):
            return lay
        if offset == lay["size"] and not path:
            return "the record's end"
        if offset >= lay["size"]:
            return "beyond the record" if not path else "beyond a field's record"
        best = None
        for start, size, kind, payload in lay["entries"]:
            if start <= offset < start + size:
                if kind == "field" and best is not None and best[2] == "field":
                    continue
                best = (start, size, kind, payload)
                if kind != "base":
                    break
        if best is None:
            return "padding"
        start, size, kind, payload = best
        rel = offset - start
        if kind == "vptr":
            return "the vtable pointer"
        if kind == "bits":
            return "a bit-field"
        if kind == "base":
            return self.resolve(payload, rel, path, shadow | lay["own"])
        fname, d = payload
        if path and not fname:
            pass
        if fname and not path and fname in shadow:
            return "a base's field a derived class's field hides"
        return self._into(d, rel, path + ((fname,) if fname else ()))

    def _into(self, d, rel, path):
        if d[0] == "a":
            sized = self.describe(d[1])
            if isinstance(sized, str):
                return sized
            esize = sized[0]
            if esize <= 0:
                return "an array of empty elements"
            index, rem = divmod(rel, esize)
            path = path + (f"[{index}]",)
            if rem == 0 and d[1][0] != "r":
                return path, 0, ""
            return self._into(d[1], rem, path)
        if d[0] == "r":
            found = self.resolve(d[1], rel, path)
            if isinstance(found, str) and found in ("the record's end",):
                return path, rel, "inside a field"
            return found
        if rel == 0:
            return path, 0, ""
        return path, rel, "inside a field"


def _designator(path):
    out = ""
    for part in path:
        if part.startswith("["):
            out += part
        else:
            out += ("." if out else "") + part
    return out


class Result:
    SECTIONS = (("left", "raw offsets left as they are"),
                ("sizes", "sizes in the console's bytes of whole records, left as they are"),
                ("vptrs", "records with a vtable pointer, as the console lays them out"),
                ("unaligned", "aggregates of static storage the alignment rule leaves as they are"),
                ("neighbors", "casts of a variable's address to a pointer to a larger type, which read past it"),
                ("in_bounds", "such casts [rewrite.layout] in_bounds names, which a review found stay in the variable"),
                ("stale", "[rewrite.layout] in_bounds entries that name no such cast"))
    # What sl_port.py rewrite --faults fails on: a read past a variable the port neither overrides nor reviewed, and a
    # review of a cast the decompilation no longer has.
    FAULTS = ("neighbors", "stale")

    def __init__(self):
        self.edits = {}
        self.counts = {}
        self.left = []  # (file, offset, reason)
        self.sizes = []  # (file, offset, record, size, call)
        self.vptrs = []  # (file, offset, record, vptr, size)
        self.unaligned = []  # (file, offset, variable, reason)
        self.neighbors = []  # (file, offset, variable, what it is read as, its in_bounds entry)
        self.in_bounds = []  # the same
        self.stale = []  # (None, 0, the entry)


def solve(facts, conf):
    records = {}
    sites = {}
    sizes = {}
    aligns = {}
    neighbors = {}
    for fact in facts:
        if fact[0] == "REC":
            records.setdefault(fact[1], fact)
        elif fact[0] == "SITE":
            sites.setdefault((fact[1], fact[2], fact[3]), fact)
        elif fact[0] == "SIZE":
            sizes.setdefault((fact[1], fact[2], fact[3]), fact)
        elif fact[0] == "ALIGN":
            # A template's text, aligned by its own declaration, is also an instantiation's, which is listed.
            found = aligns.get((fact[1], fact[2]))
            if found is None or (found[3] is None and fact[3] is not None):
                aligns[(fact[1], fact[2])] = fact
        elif fact[0] == "NEIGHBOR":
            neighbors.setdefault((fact[1], fact[2]), fact)
    layouts = _Layouts(records)
    result = Result()
    counts = result.counts
    edits = {}
    for where in sorted(sites, key=lambda w: (w[0], w[1], w[2] or 0)):
        _, file, offset, begin, end, key, spelling, form, value, scale, text, tmpl = sites[where]
        if key is None:
            result.left.append((file, offset, f"{spelling} + {value:#x}: {form}"))
            continue
        if begin is None:
            result.left.append((file, offset, f"{spelling} + {value:#x}: {text}"))
            continue
        if tmpl:
            result.left.append((file, offset, f"{spelling} + {value:#x}: in a template"))
            continue
        found = layouts.resolve(key, value)
        lay = layouts.get(key)
        name = lay["name"] if not isinstance(lay, str) else spelling
        if isinstance(found, str):
            result.left.append((file, offset, f"{spelling or name} + {value:#x}: {found}"))
            continue
        path, rem, note = found
        if not spelling:
            result.left.append((file, offset, f"{value:#x}: a record with no name to spell"))
            continue
        if form == "int":
            result.left.append((file, offset, f"{spelling} + {value:#x}: an integer's sum, {_designator(path)}"))
            continue
        designator = _designator(path)
        if note or rem:
            # Inside a scalar: the host's field differs in size or byte order, so no name says the same thing.
            result.left.append((file, offset, f"{spelling} + {value:#x}: inside {designator}, at {rem:#x}"))
            continue
        if form == "index":
            if scale <= 0:
                result.left.append((file, offset, f"{spelling} + {value:#x}: an index of an empty element"))
                continue
            new = f"__builtin_offsetof({spelling}, {designator})" + (f" / {scale}" if scale > 1 else "")
            counts["indexes named"] = counts.get("indexes named", 0) + 1
        else:
            new = f"__builtin_offsetof({spelling}, {designator})"
            counts["offsets named"] = counts.get("offsets named", 0) + 1
        edits.setdefault(file, []).append((begin, end, f"({new})".encode()))
    for where in sorted(sizes, key=lambda w: (w[0], w[1], w[2] or 0)):
        _, file, offset, begin, end, key, spelling, value, call, arity = sizes[where]
        lay = layouts.get(key)
        if isinstance(lay, str) or lay["size"] <= 0 or value % lay["size"]:
            continue
        count = value // lay["size"]
        if spelling and (call in _ALLOCATORS or call in conf["allocators"]) and (count == 1 or arity == 1):
            # A whole number of records from an allocator of one argument: an array of them.
            edits.setdefault(file, []).append(
                (begin, end, (f"sizeof({spelling})" if count == 1 else f"({count} * sizeof({spelling}))").encode()))
            counts["sizes named"] = counts.get("sizes named", 0) + 1
            continue
        # Given to a function not known to allocate, or more than one record to an allocator of more arguments: a size
        # the host's records may outgrow, which no rule here can name.
        size = f"{value:#x}" if count == 1 else f"{value:#x}, {count} records"
        result.sizes.append((file, offset, spelling or lay["name"], size, call))
    placed = set()
    for where in sorted(aligns):
        _, file, offset, at, text, name, size, reason = aligns[where]
        if reason is not None:
            result.unaligned.append((file, offset, name, f"{size:#x} bytes, {reason}"))
            continue
        if (file, at) in placed:
            continue
        placed.add((file, at))
        edits.setdefault(file, []).append((at, at, text))
        counts["aggregates aligned"] = counts.get("aggregates aligned", 0) + 1
    reviewed = {tuple(entry.split()): entry for entry in conf["in_bounds"]}
    named = set()
    for where in sorted(neighbors):
        _, file, offset, name, own, spelling, size, relative, function = neighbors[where]
        key = (relative, function, name)
        entry = (file, offset, name, f"{own:#x} bytes, read as {spelling} of {size:#x}", " ".join(key))
        if key in reviewed:
            named.add(key)
            result.in_bounds.append(entry)
        else:
            result.neighbors.append(entry)
    for key in sorted(set(reviewed) - named):
        result.stale.append((None, 0, reviewed[key]))
    seen = set()
    for key in sorted(records):
        lay = layouts.get(key)
        if isinstance(lay, str) or not lay["dynamic"] or not lay["name"] or lay["name"] in seen:
            continue
        seen.add(lay["name"])
        place = key.rsplit("@", 1)[-1].rsplit(":", 1)
        if len(place) == 2 and place[1].isdigit():
            result.vptrs.append((place[0], int(place[1]), lay["name"], f"vptr {lay['vptr']:#x}",
                                 f"size {lay['size']:#x}"))
    result.edits = edits
    counts["records modeled"] = sum(1 for k in records if not isinstance(layouts.get(k), str))
    counts["records not modeled"] = sum(1 for k in records if isinstance(layouts.get(k), str))
    return result
