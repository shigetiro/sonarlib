# SPDX-License-Identifier: GPL-3.0-or-later
"""CodeWarrior's mangled names, read into what a definition in the source can be matched by.

A mangled name is a base name, '__', then optionally the qualifiers and a 'C' for a const method, then 'F' and the
parameters: 'create__10daObjIto_cFv', 'getMainBckData__9daAlink_cCFQ29daAlink_c11daAlink_ANM', 'dKyr_odour_init__Fv'.
Qualifiers are a length and a name, or 'Q<n>' and n of them; a template's arguments are part of its name's length,
'8TVec3<f>'. Constructors, destructors and operators have special base names ('__ct', '__dt', '__as' and the rest).
A name with no such form is a C name, as is a placeholder such as 'fn_80012345'.
"""

from dataclasses import dataclass

# CodeWarrior's operator names, as clang spells the operator.
OPERATORS = {
    "__nw": "operator new", "__dl": "operator delete", "__nwa": "operator new[]", "__dla": "operator delete[]",
    "__pl": "operator+", "__mi": "operator-", "__ml": "operator*", "__dv": "operator/", "__md": "operator%",
    "__er": "operator^", "__ad": "operator&", "__or": "operator|", "__co": "operator~", "__nt": "operator!",
    "__as": "operator=", "__lt": "operator<", "__gt": "operator>", "__apl": "operator+=", "__ami": "operator-=",
    "__aml": "operator*=", "__adv": "operator/=", "__amd": "operator%=", "__aer": "operator^=",
    "__aad": "operator&=", "__aor": "operator|=", "__ls": "operator<<", "__rs": "operator>>",
    "__ars": "operator>>=", "__als": "operator<<=", "__eq": "operator==", "__ne": "operator!=",
    "__le": "operator<=", "__ge": "operator>=", "__aa": "operator&&", "__oo": "operator||", "__pp": "operator++",
    "__mm": "operator--", "__cm": "operator,", "__rm": "operator->*", "__rf": "operator->", "__cl": "operator()",
    "__vc": "operator[]",
}

BUILTINS = set("vbcsilxfdrw")


@dataclass
class Name:
    """A mangled name read: its qualifiers (each without template arguments), its base name as clang spells a
    definition's, whether it is a const method, its count of parameters, None for a C name, and its parameters as
    mangled, 'Ui' or 'PFi_vRC5Actor' or 'v' for none, None for a C name or a name given without them."""

    qualifiers: list
    base: str
    const: bool
    params: int | None
    mangled: str
    signature: str | None = None

    @property
    def is_c(self):
        return self.params is None


class _Reader:
    def __init__(self, text):
        self.text = text
        self.pos = 0

    def peek(self):
        return self.text[self.pos] if self.pos < len(self.text) else ""

    def done(self):
        return self.pos >= len(self.text)

    def number(self):
        start = self.pos
        while self.peek().isdigit():
            self.pos += 1
        if start == self.pos:
            raise ValueError("a number")
        return int(self.text[start:self.pos])

    def named(self):
        """A length and that many characters."""
        length = self.number()
        if length == 0 or self.pos + length > len(self.text):
            raise ValueError("a name's length")
        name = self.text[self.pos:self.pos + length]
        self.pos += length
        return name

    def qualified(self):
        """A 'Q<n>' list of names, or one name."""
        if self.peek() == "Q":
            self.pos += 1
            if not self.peek().isdigit():
                raise ValueError("Q's count")
            count = int(self.peek())
            self.pos += 1
            return [self.named() for _ in range(count)]
        return [self.named()]

    def type(self):
        """One type; returns False for '...' so it is not counted as a parameter."""
        while self.peek() in ("C", "V", "P", "R", "U", "S") and self.peek():
            self.pos += 1
        c = self.peek()
        if c == "e":
            self.pos += 1
            return False
        if c in BUILTINS and c:
            self.pos += 1
            return True
        if c.isdigit() or c == "Q":
            self.qualified()
            return True
        if c == "F":
            self.pos += 1
            self.parameters()
            if self.peek() != "_":
                raise ValueError("a function type's return")
            self.pos += 1
            self.type()
            return True
        if c == "A":
            self.pos += 1
            self.number()
            if self.peek() != "_":
                raise ValueError("an array's '_'")
            self.pos += 1
            self.type()
            return True
        if c == "M":
            self.pos += 1
            self.qualified()
            self.type()
            return True
        raise ValueError(f"a type at {c!r}")

    def parameters(self):
        if self.peek() == "v" and self.pos + 1 in (len(self.text),) or self.text[self.pos:self.pos + 2] == "v_":
            self.pos += 1
            return 0
        count = 0
        while not self.done() and self.peek() != "_":
            if self.type():
                count += 1
        return count


def strip_template(name):
    """'TVec3<f>' as clang spells the class: 'TVec3'."""
    at = name.find("<")
    return name[:at] if at > 0 else name


def _read(base, rest, mangled):
    reader = _Reader(rest)
    qualifiers = []
    if reader.peek() != "F":
        qualifiers = reader.qualified()
    const = False
    if reader.peek() == "C":
        const = True
        reader.pos += 1
    if reader.peek() != "F":
        raise ValueError("no 'F'")
    reader.pos += 1
    start = reader.pos
    params = reader.parameters()
    if not reader.done():
        raise ValueError("left over")
    signature = rest[start:]
    plain = [strip_template(q) for q in qualifiers]
    if base == "__ct":
        if not plain:
            raise ValueError("a constructor of nothing")
        base = plain[-1]
    elif base == "__dt":
        if not plain:
            raise ValueError("a destructor of nothing")
        base = "~" + plain[-1]
    elif base in OPERATORS:
        base = OPERATORS[base]
    elif base.startswith("__op"):
        base = "operator " + base[4:]
    return Name(plain, strip_template(base), const, params, mangled, signature)


def parse(mangled):
    """The name read, trying each '__' that can end the base name from the left; a C name when none reads."""
    start = 2 if mangled.startswith("__") else 1
    at = mangled.find("__", start)
    while at > 0:
        try:
            return _read(mangled[:at], mangled[at + 2:], mangled)
        except ValueError:
            pass
        at = mangled.find("__", at + 1)
    return Name([], mangled, False, None, mangled)
