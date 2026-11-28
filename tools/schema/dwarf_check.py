# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks a schema's `same` structures against the C types a binary's DWARF describes, in gdb's Python.

A `same` structure's C type has the console's layout, so each of its members is converted
by a line of the schema. This reads the schema as `sl-schema --describe` wrote it and fails, naming the schema's line
and the C member, when:

  - a member is named by no line, through unnamed members and member paths alike. A member inside a union a `union`
    line converts, in a union's arm no line names while another arm is named, or listed as the port's is not;
  - a field's element size or counts differ from the member's;
  - a structure field's schema names a C type other than the member's;
  - a bits line's members are not one run of bit-fields in declaration order, with their widths and signedness,
    inside the line's container;
  - two lines name one member, other than a union's line and its cases' lines, or lines in different cases;
  - the C type has no DWARF, as in a build without debug information.

A structure without `same` widens and narrows by design and is not checked. A description with no `same` structure
fails. cmake/SonarTools.cmake's sonar_add_schema_check runs it:

usage: gdb -batch -nx -x dwarf_check.py --args BINARY DESCRIPTION [CTYPE.PATH]...

Each CTYPE.PATH is a member the port converts in its own code, with CTYPE as the schema names the type; the check
skips it, and fails on one the type does not have. Prints each failure and how many structures it checked, and exits
1 on a failure, else 0.
"""

import shlex

import gdb


class Line:
    """One line of a structure's description: a field, bits, union, case or else."""

    def __init__(self, words):
        self.number = int(words[0])
        self.kind = words[1]
        self.path = ""
        self.offset = self.size = 0
        self.type = ""
        self.counts = []
        self.bits = []  # (member, width, signed), from the most significant bit
        self.arms = []  # a union's cases and else
        self.lines = []  # a case's or else's lines
        if self.kind in ("case", "else"):
            return
        self.path = words[2]
        self.offset = int(words[4])
        self.size = int(words[6])
        if self.kind == "bits":
            for member in words[7:]:
                name, width = member.split(":")
                self.bits.append((name, int(width.rstrip("s")), width.endswith("s")))
        elif self.kind == "field":
            self.type = words[7]
            rest = words[8:]
            for key, value in zip(rest[::2], rest[1::2]):
                if key == "counts":
                    self.counts = [int(count) for count in value.split(",")]


class Struct:
    def __init__(self, words):
        self.name = words[1]
        self.number = int(words[3])
        self.ctype = words[7]
        self.same = "same" in words[8:]  # then perhaps "order le", which the layout does not change
        self.lines = []


def read_description(path):
    """The description's structures, each line under its structure, union or case by its indent."""
    structs = []
    parents = {}
    with open(path, encoding="utf-8") as file:
        for text in file:
            if not text.strip():
                continue
            depth = (len(text) - len(text.lstrip(" "))) // 4
            words = shlex.split(text)
            if words[0] == "struct":
                structs.append(Struct(words))
                parents = {1: structs[-1].lines}
                continue
            line = Line(words)
            parents[depth].append(line)
            if line.kind == "union":
                parents[depth + 1] = line.arms
            elif line.kind in ("case", "else"):
                parents[depth + 1] = line.lines
    return structs


def members(t):
    """A structure's or union's data members, each with its index among the type's fields."""
    t = t.strip_typedefs()
    if t.code not in (gdb.TYPE_CODE_STRUCT, gdb.TYPE_CODE_UNION):
        return []
    return [(i, f) for i, f in enumerate(t.fields()) if hasattr(f, "bitpos") and not f.artificial]


def unnamed(f):
    return not f.name or f.is_base_class


def find(t, name, key, bitpos):
    """The member `name` of t, through unnamed members: its field, key (the indices down to it) and bit position."""
    for i, f in members(t):
        if f.name == name and not f.is_base_class:
            return f, key + (i,), bitpos + f.bitpos
    for i, f in members(t):
        if unnamed(f):
            found = find(f.type, name, key + (i,), bitpos + f.bitpos)
            if found:
                return found
    return None


def resolve(t, path):
    """A member path's field, key and bit position in t, or None."""
    found = (None, (), 0)
    for name in path.split("."):
        found = find(t, name, found[1], found[2])
        if not found:
            return None
        t = found[0].type
    return found


def peel(t):
    """An array type's counts, outermost first, and its element type."""
    counts = []
    while t.strip_typedefs().code == gdb.TYPE_CODE_ARRAY:
        t = t.strip_typedefs()
        low, high = t.range()
        counts.append(high - low + 1)
        t = t.target()
    return counts, t


def shown(counts):
    return "".join("[%d]" % count for count in counts) or "no counts"


def lookup(ctype):
    try:
        return gdb.lookup_type(ctype)
    except gdb.error:
        return None


class Check:
    def __init__(self, structs):
        self.structs = {s.name: s for s in structs}
        self.failures = []

    def fail(self, number, ctype, member, text):
        where = "line %d: " % number if number else ""
        self.failures.append("%s%s%s: %s" % (where, ctype, "." + member if member else "", text))

    def missing(self, number, ctype):
        self.fail(number, ctype, "", "no DWARF for the type: the build needs debug information (Debug or RelWithDebInfo)")

    def port_converts(self, entries):
        """The keys of the members the port converts, by C type."""
        exempt = {}
        for entry in entries:
            ctype, _, path = entry.partition(".")
            t = lookup(ctype)
            found = resolve(t, path) if t and path else None
            if not path:
                self.fail(0, "PORT_CONVERTS " + ctype, "", "give CTYPE.PATH")
            elif not t:
                self.missing(0, "PORT_CONVERTS " + ctype)
            elif not found:
                self.fail(0, "PORT_CONVERTS " + ctype, path, "the type has no such member")
            else:
                exempt.setdefault(ctype, set()).add(found[1])
        return exempt

    def struct(self, s, exempt):
        root = lookup(s.ctype)
        if not root:
            self.missing(s.number, s.ctype)
            return
        self.root = root
        self.ctype = s.ctype
        self.named = {}  # a member's key: the lines naming it, each (number, scope, whether a union line)
        self.under = {}  # a member's key: the lines naming a member inside it
        self.lines(s.lines, ())
        self.coverage(s, exempt)

    def lines(self, lines, scope):
        """Checks each line, with its scope: the (union line, arm) pairs it is inside."""
        for line in lines:
            if line.kind == "bits":
                self.bits(line, scope)
                continue
            found = self.member(line, line.path, scope, line.kind == "union")
            if found:
                self.field(line, found[0])
            for arm, case in enumerate(line.arms):
                self.lines(case.lines, scope + ((line.number, arm),))

    def member(self, line, path, scope, union):
        """Resolves a line's member and records it, failing on one another line names."""
        found = resolve(self.root, path)
        if not found:
            self.fail(line.number, self.ctype, path, "the type has no such member")
            return None
        key = found[1]
        this = (line.number, scope, union)
        others = self.named.get(key, []) + self.under.get(key, [])
        for n in range(1, len(key)):
            others += self.named.get(key[:n], [])
            self.under.setdefault(key[:n], []).append(this)
        for other in others:
            if not self.apart(this, other):
                self.fail(line.number, self.ctype, path, "line %d names it too" % other[0])
        self.named.setdefault(key, []).append(this)
        return found

    @staticmethod
    def apart(a, b):
        """Whether two lines may name overlapping members: a union's line and a line in its cases, or two lines in
        different cases of one union."""
        if a[2] and any(union == a[0] for union, _ in b[1]) or b[2] and any(union == b[0] for union, _ in a[1]):
            return True
        arms = dict(b[1])
        return any(union in arms and arms[union] != arm for union, arm in a[1])

    def field(self, line, f):
        if f.bitsize:
            self.fail(line.number, self.ctype, line.path, "is a bit-field, which a bits line names")
            return
        counts, element = peel(f.type)
        if counts != line.counts:
            self.fail(line.number, self.ctype, line.path, "%s in C, %s in the schema" % (shown(counts), shown(line.counts)))
        if element.sizeof != line.size:
            self.fail(line.number, self.ctype, line.path,
                      "element size %d in C, %d in the schema" % (element.sizeof, line.size))
        if line.kind != "field" or line.type not in self.structs:
            return
        schema = self.structs[line.type]
        t = lookup(schema.ctype)
        if not t:
            self.missing(line.number, schema.ctype)
        elif t.strip_typedefs().unqualified() != element.strip_typedefs().unqualified():
            self.fail(line.number, self.ctype, line.path,
                      "is %s in C, but the schema's %s is %s" % (element, schema.name, schema.ctype))

    def bits(self, line, scope):
        previous = None
        for name, width, signed in line.bits:
            found = self.member(line, name, scope, False)
            if not found:
                previous = None
                continue
            f, key, bitpos = found
            if not f.bitsize:
                self.fail(line.number, self.ctype, name, "is not a bit-field")
                previous = None
                continue
            if previous and (key[:-1] != previous[1][:-1] or key[-1] != previous[1][-1] + 1):
                self.fail(line.number, self.ctype, name, "does not follow %s in C's bit-fields" % previous[0])
            if f.bitsize != width:
                self.fail(line.number, self.ctype, name, "%d bits wide in C, %d in the schema" % (f.bitsize, width))
            if (gdb.Value(-1).cast(f.type) < 0) != signed:
                self.fail(line.number, self.ctype, name,
                          "unsigned in C, signed in the schema" if signed else "signed in C, unsigned in the schema")
            if bitpos < line.offset * 8 or bitpos + f.bitsize > (line.offset + line.size) * 8:
                self.fail(line.number, self.ctype, name,
                          "bits %d to %d, outside the line's bytes %d to %d"
                          % (bitpos, bitpos + f.bitsize - 1, line.offset, line.offset + line.size - 1))
            previous = (name, key)

    def coverage(self, s, exempt):
        """Fails on each member no line names."""
        covered = set(self.named) | exempt.get(s.ctype, set())
        touched = {key[:n] for key in covered for n in range(1, len(key) + 1)}

        def walk(f, key, path):
            if key in covered:
                return
            path = path if unnamed(f) else path + [f.name]
            if key in touched:
                inside(f.type, key, path, True)
            elif unnamed(f):
                inside(f.type, key, path, False)
            else:
                self.fail(s.number, s.ctype, ".".join(path), "is named by no line")

        def inside(t, key, path, named_arms):
            """A type's members; in a union with a named arm, the named arms only."""
            union = t.strip_typedefs().code == gdb.TYPE_CODE_UNION
            for i, f in members(t):
                if not (union and named_arms) or key + (i,) in touched:
                    walk(f, key + (i,), path)

        inside(self.root, (), [], True)


def main():
    # gdb keeps BINARY as the file it reads, and the rest as the arguments it would run it with.
    args = gdb.string_to_argv(gdb.parameter("args") or "")
    if not gdb.current_progspace().filename or not args:
        print("usage: gdb -batch -nx -x dwarf_check.py --args BINARY DESCRIPTION [CTYPE.PATH]...")
        return 1
    structs = read_description(args[0])
    check = Check(structs)
    exempt = check.port_converts(args[1:])
    same = [s for s in structs if s.same]
    for s in same:
        check.struct(s, exempt)
    if not same:
        check.failures.append("%s: no structure is same, so none is checked" % args[0])
    for failure in check.failures:
        print(failure)
    print("dwarf_check: %d structure%s checked, %d failure%s"
          % (len(same), "" if len(same) == 1 else "s", len(check.failures), "" if len(check.failures) == 1 else "s"))
    return 1 if check.failures else 0


try:
    status = main()
except Exception as error:  # a description it cannot read, or gdb's own error
    print("dwarf_check: %s" % error)
    status = 1
gdb.execute("quit %d" % status)
