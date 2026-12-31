"""Reader for binary FBX files (version 7.x), enough to bake the visitors.

Parses the node tree, then the object graph (objects and the connections
between them). Nothing in the file is executed; it is only data.
"""
import struct
import zlib

import numpy as np

MAGIC = b"Kaydara FBX Binary  \x00"

_ARRAY_TYPES = {
    ord("f"): ("<f4", 4),
    ord("d"): ("<f8", 8),
    ord("l"): ("<i8", 8),
    ord("i"): ("<i4", 4),
    ord("b"): ("<u1", 1),
}

_SCALARS = {
    ord("Y"): ("<h", 2),
    ord("I"): ("<i", 4),
    ord("F"): ("<f", 4),
    ord("D"): ("<d", 8),
    ord("L"): ("<q", 8),
}


class Node:
    """One FBX node: a name, a list of property values and child nodes."""

    __slots__ = ("name", "props", "children")

    def __init__(self, name, props, children):
        self.name = name
        self.props = props
        self.children = children

    def find(self, name):
        found = None
        for c in self.children:
            if found is None and c.name == name:
                found = c
        return found

    def find_all(self, name):
        return [c for c in self.children if c.name == name]

    def value(self, name, default=None):
        """First property of the named child, or default."""
        c = self.find(name)
        result = default
        if c is not None and c.props:
            result = c.props[0]
        return result

    def p70(self, name, default=None):
        """A value from the Properties70 block (a list for vectors)."""
        result = default
        block = self.find("Properties70")
        if block is not None:
            for p in block.children:
                if result is default and p.props and p.props[0] == name:
                    values = p.props[4:]
                    if len(values) == 1:
                        result = values[0]
                    else:
                        result = list(values)
        return result


def _read_prop(data, pos):
    t = data[pos]
    pos += 1
    if t in _SCALARS:
        fmt, size = _SCALARS[t]
        value = struct.unpack_from(fmt, data, pos)[0]
        pos += size
    elif t == ord("C"):
        value = data[pos] != 0
        pos += 1
    elif t in _ARRAY_TYPES:
        count, encoding, length = struct.unpack_from("<III", data, pos)
        pos += 12
        raw = data[pos:pos + length]
        pos += length
        if encoding == 1:
            raw = zlib.decompress(raw)
        dtype, size = _ARRAY_TYPES[t]
        if len(raw) != count * size:
            raise ValueError("array size mismatch at %d" % pos)
        value = np.frombuffer(raw, dtype=dtype).copy()
    elif t == ord("S") or t == ord("R"):
        length = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        value = bytes(data[pos:pos + length])
        pos += length
        if t == ord("S"):
            value = value.decode("utf-8", errors="replace")
    else:
        raise ValueError("unknown property type %r at %d" % (chr(t), pos - 1))
    return value, pos


def _read_node(data, pos, wide):
    if wide:
        end, nprops, _ = struct.unpack_from("<QQQ", data, pos)
        pos += 24
    else:
        end, nprops, _ = struct.unpack_from("<III", data, pos)
        pos += 12
    name_len = data[pos]
    pos += 1
    node = None
    if end == 0:
        pos = pos + name_len
    else:
        if end > len(data) or end < pos:
            raise ValueError("bad node end at %d" % pos)
        name = data[pos:pos + name_len].decode("utf-8", errors="replace")
        pos += name_len
        props = []
        for _ in range(nprops):
            value, pos = _read_prop(data, pos)
            props.append(value)
        children = []
        sentinel = 25 if wide else 13
        while pos < end:
            if end - pos == sentinel and not any(data[pos:end]):
                pos = end
            else:
                child, pos = _read_node(data, pos, wide)
                if child is not None:
                    children.append(child)
        node = Node(name, props, children)
        pos = end
    return node, pos


def load(path):
    """Read a binary FBX file and return (version, root Node)."""
    data = path.read_bytes()
    if not data.startswith(MAGIC):
        raise ValueError("%s is not a binary FBX file" % path)
    version = struct.unpack_from("<I", data, 23)[0]
    wide = version >= 7500
    pos = 27
    top = []
    done = False
    while not done and pos < len(data):
        node, pos = _read_node(data, pos, wide)
        if node is None:
            done = True
        else:
            top.append(node)
    return version, Node("root", [], top)


def clean_name(raw):
    """Object names are stored as 'name\\x00\\x01Class'."""
    return raw.split("\x00")[0]


def matrix(node, child_name):
    """A 4x4 matrix property as a column-vector numpy matrix."""
    return np.array(node.find(child_name).props[0], dtype=np.float64).reshape(4, 4).T


class Scene:
    """The objects of an FBX file and the connections between them."""

    def __init__(self, path):
        self.version, self.root = load(path)
        self.objects = {}
        for n in self.root.find("Objects").children:
            self.objects[n.props[0]] = n
        self.parents = {}
        self.children = {}
        for c in self.root.find("Connections").children:
            prop = c.props[3] if len(c.props) > 3 else ""
            child = c.props[1]
            parent = c.props[2]
            self.parents.setdefault(child, []).append((parent, prop))
            self.children.setdefault(parent, []).append((child, prop))

    def global_setting(self, name, default=None):
        return self.root.find("GlobalSettings").p70(name, default)

    def of_type(self, name, sub=None):
        """(id, node) of every object of a type, optionally of a subtype."""
        out = []
        for oid, n in self.objects.items():
            if n.name == name and (sub is None or (len(n.props) > 2 and n.props[2] == sub)):
                out.append((oid, n))
        return out

    def name_of(self, oid):
        return clean_name(self.objects[oid].props[1])

    def sub_of(self, oid):
        return self.objects[oid].props[2]

    def kids(self, oid, name=None, sub=None):
        """(id, property) of the objects connected under oid."""
        out = []
        for child, prop in self.children.get(oid, []):
            n = self.objects.get(child)
            if n is not None and (name is None or n.name == name) and (sub is None or n.props[2] == sub):
                out.append((child, prop))
        return out

    def ups(self, oid, name=None):
        """(id, property) of the objects oid is connected to."""
        out = []
        for parent, prop in self.parents.get(oid, []):
            n = self.objects.get(parent)
            if n is not None and (name is None or n.name == name):
                out.append((parent, prop))
        return out

    def bind_pose(self):
        """Node id -> 4x4 world matrix (column vectors, file units) from the BindPose."""
        poses = {}
        for _, n in self.of_type("Pose", "BindPose"):
            for pn in n.find_all("PoseNode"):
                poses[pn.find("Node").props[0]] = matrix(pn, "Matrix")
        return poses
