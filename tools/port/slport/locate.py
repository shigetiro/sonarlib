# SPDX-License-Identifier: GPL-3.0-or-later
"""Locating a function or an object of the original by its module and address: its symbol, split and unit from the
decompilation's tables, and its definition in the unit's source or a header it includes, through clang."""

import difflib
import fnmatch
import hashlib
import os
import sys
from dataclasses import dataclass

from . import cwnames
from .decomp import Error, clang_arguments, format_address, split_of, unit_of

# How much nearer by difflib's ratio one definition's text must be than the next's to be taken.
NEARER = 0.1


@dataclass
class Symbol:
    module: str
    section: str
    address: int
    name: str
    unit: object  # decomp.Unit
    type: str = "function"  # the symbol's type: "function" or "object"

    @property
    def address_text(self):
        return format_address(self.section, self.address)


def find_symbol(decomp, module, section, address):
    """The symbol, a function or an object, its split and its unit, which must have a C or C++ source."""
    symbols = decomp.symbols(module)
    found = symbols.get((section, address))
    if found is None:
        raise Error(f"{module}: no symbol at {format_address(section, address)}")
    name, attributes = found
    if attributes.get("type") not in ("function", "object"):
        raise Error(f"{module}: {name} at {format_address(section, address)} is not a function or an object")
    path = split_of(decomp.splits(module), section, address)
    if path is None:
        raise Error(f"{module}: no split covers {format_address(section, address)}")
    unit = unit_of(decomp.units, module, path)
    if not unit.source:
        raise Error(f"{module}: {name}'s unit {unit.name} has no source")
    if not unit.compiles:
        raise Error(f"{module}: {name}'s unit {unit.name} is not C or C++: {unit.source}")
    return Symbol(module, section, address, name, unit, attributes["type"])


@dataclass
class Definition:
    file: str  # absolute
    begin: int
    end: int
    qualifiers: list
    base: str
    params: int
    const: bool
    macro: bool  # made by a macro, or not in one file
    line: int
    signature: str | None  # its parameters as CodeWarrior mangles them; None where a type has no such form here
    joined: bool = False  # an object's, declared in one declaration with others

    def text(self):
        with open(self.file, "rb") as file:
            return file.read()[self.begin:self.end]


_cindex = None
_warned = set()  # the sources whose parse errors were reported: once a source, however many edits it holds


def cindex():
    """clang's Python bindings, loaded once; an Error when they or libclang do not load."""
    global _cindex
    if _cindex is None:
        try:
            import clang.cindex as module
            from .rewrite import _configure_libclang

            _configure_libclang(module)
            module.Index.create()
        except Exception as error:  # an ImportError, or libclang's own failure to load
            raise Error(f"locating needs clang's Python bindings (clang.cindex) and libclang: {error}")
        _cindex = module
    return _cindex


def _scopes(ci):
    kinds = ci.CursorKind
    scopes = {kinds.NAMESPACE, kinds.LINKAGE_SPEC, kinds.CLASS_DECL, kinds.STRUCT_DECL, kinds.UNION_DECL,
              kinds.CLASS_TEMPLATE, kinds.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION, kinds.UNEXPOSED_DECL}
    functions = {kinds.FUNCTION_DECL, kinds.CXX_METHOD, kinds.CONSTRUCTOR, kinds.DESTRUCTOR,
                 kinds.CONVERSION_FUNCTION, kinds.FUNCTION_TEMPLATE}
    named = {kinds.NAMESPACE, kinds.CLASS_DECL, kinds.STRUCT_DECL, kinds.UNION_DECL, kinds.CLASS_TEMPLATE,
             kinds.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION}
    return scopes, functions, named


def _qualifiers(ci, cursor, named):
    out = []
    parent = cursor.semantic_parent
    while parent is not None and parent.kind != ci.CursorKind.TRANSLATION_UNIT:
        if parent.kind in named and parent.spelling:
            out.insert(0, parent.spelling)
        parent = parent.semantic_parent
    return out


class _Unwritten(Exception):
    """A type the encoding below does not write: a dependent type, a member pointer, a non-type template
    argument, an unnamed class."""


def _builtins(ci):
    kinds = ci.TypeKind
    return {kinds.VOID: "v", kinds.BOOL: "b", kinds.CHAR_S: "c", kinds.CHAR_U: "c", kinds.SCHAR: "Sc",
            kinds.UCHAR: "Uc", kinds.SHORT: "s", kinds.USHORT: "Us", kinds.INT: "i", kinds.UINT: "Ui",
            kinds.LONG: "l", kinds.ULONG: "Ul", kinds.LONGLONG: "x", kinds.ULONGLONG: "Ux", kinds.FLOAT: "f",
            kinds.DOUBLE: "d", kinds.LONGDOUBLE: "r", kinds.WCHAR: "w"}


def _class_name(ci, cursor):
    """A class's or enum's name with its enclosing namespaces and classes, as CodeWarrior writes it: '5Actor',
    'Q24game5Value', '8TVec3<f>'."""
    kinds = ci.CursorKind
    names = []
    while cursor is not None and cursor.kind != kinds.TRANSLATION_UNIT:
        if cursor.kind == kinds.LINKAGE_SPEC:
            cursor = cursor.semantic_parent
            continue
        if cursor.kind not in (kinds.NAMESPACE, kinds.CLASS_DECL, kinds.STRUCT_DECL, kinds.UNION_DECL,
                               kinds.ENUM_DECL) or not cursor.spelling or cursor.is_anonymous():
            raise _Unwritten
        name = cursor.spelling
        if cursor.kind != kinds.NAMESPACE:
            count = cursor.type.get_num_template_arguments()
            if count > 0:
                arguments = [cursor.type.get_template_argument_type(i) for i in range(count)]
                if any(argument.kind == ci.TypeKind.INVALID for argument in arguments):
                    raise _Unwritten
                name += "<" + ",".join(_type_code(ci, argument) for argument in arguments) + ">"
        names.insert(0, name)
        cursor = cursor.semantic_parent
    if not names or len(names) > 9:
        raise _Unwritten
    written = "".join(f"{len(name)}{name}" for name in names)
    return written if len(names) == 1 else f"Q{len(names)}{written}"


# The typedefs sonar/legacy/types.h declares int for, which the console's types.h declared long, as its mangling has
# them: a port's s32 parameter is the console's l.
_CONSOLE_LONG = {"s32": "l", "u32": "Ul"}
_TYPES_H = os.path.join("sonar", "legacy", "types.h")


def _unsugared(ci, type):
    """A type without its typedefs and elaborations, its compounds' parts still written as they were, and the code
    of the console's long where one of its typedefs is sonar/legacy/types.h's s32 or u32; else None."""
    kinds = ci.TypeKind
    long = None
    while type.kind in (kinds.TYPEDEF, kinds.ELABORATED):
        if type.kind == kinds.ELABORATED:
            type = type.get_named_type()
            continue
        declaration = type.get_declaration()
        if long is None and declaration.spelling in _CONSOLE_LONG:
            file = declaration.location.file
            if file is not None and os.path.normpath(file.name).endswith(os.sep + _TYPES_H):
                long = _CONSOLE_LONG[declaration.spelling]
        type = declaration.underlying_typedef_type
    return type, long


def _type_code(ci, type, top=False):
    """One type as CodeWarrior mangles it; a parameter's own const and volatile (top) are not part of it."""
    canonical = type.get_canonical()
    kinds = ci.TypeKind
    prefix = ""
    if not top:
        prefix = ("C" if canonical.is_const_qualified() else "") + ("V" if canonical.is_volatile_qualified() else "")
    builtins = _builtins(ci)
    if canonical.kind in builtins:
        _, long = _unsugared(ci, type)
        if long and canonical.kind in (kinds.INT, kinds.UINT):
            return prefix + long
        return prefix + builtins[canonical.kind]
    # A compound's parts are taken from the type as written, so each keeps its typedefs.
    written, _ = _unsugared(ci, type)
    if written.kind != canonical.kind:
        written = canonical
    if canonical.kind == kinds.POINTER:
        return prefix + "P" + _type_code(ci, written.get_pointee())
    if canonical.kind == kinds.LVALUEREFERENCE:
        return prefix + "R" + _type_code(ci, written.get_pointee())
    if canonical.kind == kinds.CONSTANTARRAY:
        return prefix + f"A{canonical.get_array_size()}_" + _type_code(ci, written.get_array_element_type())
    if canonical.kind == kinds.FUNCTIONPROTO:
        return prefix + "F" + _parameter_codes(ci, written) + "_" + _type_code(ci, written.get_result())
    if canonical.kind in (kinds.RECORD, kinds.ENUM):
        return prefix + _class_name(ci, canonical.get_declaration())
    raise _Unwritten


def _parameter_codes(ci, function_type):
    codes = "".join(_type_code(ci, argument, top=True) for argument in function_type.argument_types())
    if function_type.is_function_variadic():
        codes += "e"
    return codes or "v"


def _signature(ci, cursor):
    """A definition's parameters as CodeWarrior mangles them, or None where one's type has no such form here."""
    type = cursor.type
    if type.get_canonical().kind != ci.TypeKind.FUNCTIONPROTO:
        return None
    written, _ = _unsugared(ci, type)
    try:
        return _parameter_codes(ci, written if written.kind == ci.TypeKind.FUNCTIONPROTO else type.get_canonical())
    except _Unwritten:
        return None


def _made_by_macro(ci, cursor, data_of):
    extent = cursor.extent
    if extent.start.file is None or extent.end.file is None:
        return True
    if os.path.abspath(extent.start.file.name) != os.path.abspath(extent.end.file.name):
        return True
    data = data_of(os.path.abspath(extent.start.file.name))
    body = [child for child in cursor.get_children() if child.kind == ci.CursorKind.COMPOUND_STMT]
    if not body:
        return True
    start, end = body[-1].extent.start.offset, body[-1].extent.end.offset
    if data[start:start + 1] != b"{" or data[end - 1:end] != b"}" or end != extent.end.offset:
        return True
    location = cursor.location
    if location.file is None or os.path.abspath(location.file.name) != os.path.abspath(extent.start.file.name):
        return True
    at = data[location.offset:location.offset + 64].decode("latin-1")
    spelling = cursor.spelling
    if spelling.startswith("operator"):
        return not at.startswith("operator")
    return not at.startswith(spelling.split("<", 1)[0])


_SPACE = b" \t\r\n\f\v"
_WORD = frozenset(b"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$")


def _directive(data, at):
    """Whether the offset is on a preprocessor directive's line, or a line continuing one."""
    start = data.rfind(b"\n", 0, at) + 1
    previous = data[max(0, start - 3):max(0, start - 1)]
    return data[start:at].lstrip(_SPACE).startswith(b"#") or previous.endswith(b"\\") or previous == b"\\\r"


def _word_before(data, at):
    """The word that ends where only whitespace and comments lie between it and the offset, as (begin, word), or
    None where something else lies there."""
    while True:
        while at > 0 and data[at - 1] in _SPACE:
            at -= 1
        start = data.rfind(b"\n", 0, at) + 1
        line = data[start:at]
        comment = line.find(b"//")
        if comment >= 0:
            if b'"' in line[:comment] or b"'" in line[:comment] or b"/*" in line[:comment]:
                return None
            at = start + comment
            continue
        if data[at - 2:at] == b"*/":
            opening = data.rfind(b"/*", 0, at - 2)
            if opening < 0:
                return None
            at = opening
            continue
        begin = at
        while begin > 0 and data[begin - 1] in _WORD:
            begin -= 1
        return (begin, data[begin:at]) if begin < at else None


def _asm_begin(data, begin):
    """Where a CodeWarrior asm function begins: libclang's extent starts after the 'asm', and after any 'static' or
    'inline' before it. Only those words, whitespace and comments lie between; no other declaration is taken."""
    found = begin
    wanted = (b"asm",)
    while True:
        before = _word_before(data, found)
        if before is None or before[1] not in wanted or _directive(data, before[0]):
            return found
        found = before[0]
        wanted = (b"static", b"inline")


def _object_made_by_macro(ci, cursor, data_of):
    extent, location = cursor.extent, cursor.location
    if extent.start.file is None or extent.end.file is None or location.file is None:
        return True
    file = os.path.abspath(extent.start.file.name)
    if file != os.path.abspath(extent.end.file.name) or file != os.path.abspath(location.file.name):
        return True
    return not data_of(file)[location.offset:].startswith(cursor.spelling.encode())


def _object_end(data, end):
    """(end, joined): an object's definition ends after its ';', which clang's extent leaves out; joined where a ','
    follows instead, another declarator of the same declaration."""
    at = end
    while at < len(data) and data[at] in _SPACE:
        at += 1
    if data[at:at + 1] == b";":
        return at + 1, False
    return end, data[at:at + 1] == b","


def definitions(decomp, source, extra, objects=False):
    """Every function definition with a body in the source and the decompilation's headers it includes, or with
    objects every definition of an object at file or namespace scope, its ';' with it. CodeWarrior's asm functions
    parse as functions: clang's C++ and GNU C read 'asm' as a statement, so it is defined away."""
    ci = cindex()
    path = decomp.path(source)
    entry = decomp.commands.get(path)
    if entry is not None:
        directory, args = entry
        arguments = clang_arguments(directory, args, path, ["-Dasm="] + list(extra))
    else:
        language = "c++" if os.path.splitext(source)[1].lower() in (".cpp", ".cp", ".cc", ".cxx") else "c"
        arguments = ["-x", language, "-Dasm="] + list(extra)
        sys.stderr.write(f"sl_port: no compile command for {source}; parsing it as {language}\n")
    index = ci.Index.create()
    try:
        unit = index.parse(path, args=arguments)
    except ci.TranslationUnitLoadError as error:
        raise Error(f"clang cannot parse {source}: {error}")
    errors = [d for d in unit.diagnostics if d.severity >= ci.Diagnostic.Error]
    if errors and path not in _warned:
        _warned.add(path)
        first = errors[0]
        where = f"{first.location.file.name}:{first.location.line}: " if first.location.file else ""
        sys.stderr.write(f"sl_port: warning: {len(errors)} errors in clang's parse of {source}, kept as warnings; "
                         f"the first: {where}{first.spelling}\n")
    scopes, functions, named = _scopes(ci)
    root = decomp.root + os.sep
    cache = {}

    def data_of(file):
        if file not in cache:
            with open(file, "rb") as handle:
                cache[file] = handle.read()
        return cache[file]

    found = []

    def walk(cursor):
        for child in cursor.get_children():
            location = child.extent.start
            if location.file is None:
                continue
            file = os.path.abspath(location.file.name)
            if not file.startswith(root):
                continue
            if child.kind in scopes:
                walk(child)
                continue
            if objects:
                if child.kind == ci.CursorKind.VAR_DECL and child.is_definition():
                    found.append(object_definition(child, file))
                continue
            if child.kind not in functions or not child.is_definition():
                continue
            params = sum(1 for c in child.get_children() if c.kind == ci.CursorKind.PARM_DECL)
            const = child.kind == ci.CursorKind.CXX_METHOD and child.is_const_method()
            base = child.spelling.split("<", 1)[0] if not child.spelling.startswith("operator") else child.spelling
            macro = _made_by_macro(ci, child, data_of)
            begin, line = child.extent.start.offset, child.extent.start.line
            if not macro:
                data = data_of(file)
                taken = _asm_begin(data, begin)
                begin, line = taken, line - data.count(b"\n", taken, begin)
            found.append(Definition(file, begin, child.extent.end.offset, _qualifiers(ci, child, named), base,
                                    params, const, macro, line, _signature(ci, child)))

    def object_definition(cursor, file):
        macro = _object_made_by_macro(ci, cursor, data_of)
        begin, end, joined = cursor.extent.start.offset, cursor.extent.end.offset, False
        if not macro:
            end, joined = _object_end(data_of(file), end)
        return Definition(file, begin, end, _qualifiers(ci, cursor, named), cursor.spelling, 0, False, macro,
                          cursor.extent.start.line, None, joined)

    walk(unit.cursor)
    if objects:
        # A later declarator of a declaration begins where the first does: each of them is joined.
        starts = {}
        for definition in found:
            starts.setdefault((definition.file, definition.begin), []).append(definition)
        for group in starts.values():
            if len(group) > 1:
                for definition in group:
                    definition.joined = True
    return found


def _spaced(base):
    """'operator ==' and 'operator==' alike."""
    return base.replace(" ", "") if base.startswith("operator") and not base.startswith("operator ") else base


def matches(name, definition, is_object=False):
    """Whether a definition is the one a name, read by cwnames or given by 'name', names; an object's by its
    qualifiers and name alone."""
    if name.qualifiers != definition.qualifiers:
        return False
    if _spaced(name.base) != _spaced(definition.base):
        return False
    return is_object or name.params is None or name.params == definition.params


def given_name(text):
    """A qualified name given in an override's tag, 'ns::Class::method', as a Name with no parameter count."""
    parts = text.split("::")
    return cwnames.Name(parts[:-1], parts[-1], False, None, text)


@dataclass
class Located:
    symbol: Symbol
    source: str  # the file holding the definition, from the decompilation's root
    begin: int
    end: int
    text: bytes
    line: int

    @property
    def sha256(self):
        return hashlib.sha256(self.text).hexdigest()


def locate(decomp, module, section, address, extra=(), name=None, override_text=None):
    """The definition of the function or the object at the address. name is the tag's 'name', for a local function
    the source names otherwise; override_text, bytes, decides between definitions that only their text tells apart."""
    symbol = find_symbol(decomp, module, section, address)
    wanted = given_name(name) if name else cwnames.parse(symbol.name)
    is_object = symbol.type == "object"
    found = [d for d in definitions(decomp, symbol.unit.source, extra, is_object) if matches(wanted, d, is_object)]
    source = decomp.path(symbol.unit.source)
    if any(d.file == source for d in found):
        found = [d for d in found if d.file == source]
    if len(found) > 1 and wanted.signature is not None:
        # Only where some definition's types are the name's exactly: a type written wrongly here then costs the
        # choice by them, never a wrong definition.
        typed = [d for d in found if d.signature == wanted.signature]
        found = typed or found
    if len(found) > 1 and wanted.const:
        const = [d for d in found if d.const]
        found = const or found
    described = f"{symbol.name} ({module} {symbol.address_text}, unit {symbol.unit.name})"
    if not found:
        raise Error(f"no definition of {described} in {symbol.unit.source} or its headers")
    for definition in found:
        if definition.macro:
            raise Error(f"{described} is defined by a macro or across files at "
                        f"{decomp.relative(definition.file)}:{definition.line}; replace its unit instead")
        if definition.joined:
            raise Error(f"{described} is defined in one declaration with others at "
                        f"{decomp.relative(definition.file)}:{definition.line}; replace its unit instead")
    if len(found) > 1:
        where = ", ".join(f"{decomp.relative(d.file)}:{d.line}" for d in found)
        if override_text is None:
            raise Error(f"{len(found)} definitions of {described}: {where}")
        ratios = sorted(((difflib.SequenceMatcher(None, override_text, d.text(), autojunk=False).ratio(), i)
                         for i, d in enumerate(found)), reverse=True)
        if ratios[0][0] - ratios[1][0] < NEARER:
            raise Error(f"{len(found)} definitions of {described} too near the override's text to tell apart: "
                        f"{where}")
        found = [found[ratios[0][1]]]
    definition = found[0]
    return Located(symbol, decomp.relative(definition.file), definition.begin, definition.end, definition.text(),
                   definition.line)


def take(patterns, name):
    """Whether the fnmatch patterns take the unit's name. As in a .gitignore, the last pattern that matches it decides,
    and one that starts with "!" takes back what an earlier one took."""
    taken = False
    for pattern in patterns:
        negated = pattern.startswith("!")
        if fnmatch.fnmatchcase(name, pattern[1:] if negated else pattern):
            taken = not negated
    return taken


def idle(patterns, names):
    """The patterns that take none of the units' names: a pattern takes a unit it matches, and one that starts with
    "!" a unit it matches that an earlier pattern takes."""
    found = []
    for index, pattern in enumerate(patterns):
        if pattern.startswith("!"):
            used = any(fnmatch.fnmatchcase(name, pattern[1:]) and take(patterns[:index], name) for name in names)
        else:
            used = any(fnmatch.fnmatchcase(name, pattern) for name in names)
        if not used:
            found.append(pattern)
    return found
