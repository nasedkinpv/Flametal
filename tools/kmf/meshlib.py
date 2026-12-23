"""Drawing room pieces in code for kmf_tool from-obj: a mod's pieces as OBJ in the game's
coordinates (a piece a quarter tile, -0.25..0.25, or a whole tile, -0.5..0.5; the floor at z -1, a
wall's top at -2, up is -z). Used by mods/*/source/pieces.py (the Bathhouse, the Strip Club).

Set FLOOR and WALL to the mod's own texture names; a call may name any other.
"""
import math

FLOOR = "Floor"
WALL = "Wall"

class Mesh:
    def __init__(self, name):
        self.name, self.v, self.vt, self.vn, self.faces = name, [], [], [], []

    def tri(self, mat, a, b, c, n, ta=(0, 0), tb=(0, 0), tc=(0, 0)):
        """A triangle facing `n`. The game's front faces turn the other way from OBJ's: the cross
        product of their edges points away from the normal (as the game's own pieces)."""
        e1 = [b[i] - a[i] for i in range(3)]
        e2 = [c[i] - a[i] for i in range(3)]
        cr = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
        if sum(cr[i] * n[i] for i in range(3)) > 0:
            b, c, tb, tc = c, b, tc, tb
        idx = []
        for p, t in ((a, ta), (b, tb), (c, tc)):
            self.v.append(p)
            self.vt.append((t[0], 1.0 - t[1]))  # the texture's v runs down; OBJ's up
            self.vn.append(n)
            idx.append(len(self.v))
        self.faces.append((mat, idx))

    def quad(self, mat, p, n, uv):
        """p: four corners in order round the quad; uv: theirs."""
        self.tri(mat, p[0], p[1], p[2], n, uv[0], uv[1], uv[2])
        self.tri(mat, p[0], p[2], p[3], n, uv[0], uv[2], uv[3])

    def write(self, path):
        with open(path, "w") as o:
            o.write("# %s: a mod's piece (tools/kmf/meshlib.py)\n" % self.name)
            for p in self.v: o.write("v %.5f %.5f %.5f\n" % tuple(p))
            for t in self.vt: o.write("vt %.5f %.5f\n" % t)
            for n in self.vn: o.write("vn %.5f %.5f %.5f\n" % tuple(n))
            current = None
            for mat, idx in self.faces:
                if mat != current:
                    o.write("usemtl %s\n" % mat)
                    current = mat
                o.write("f " + " ".join("%d/%d/%d" % (i, i, i) for i in idx) + "\n")


UP = (0, 0, -1)


def floor(m, x0, y0, x1, y1, z=-1.0, mat=None, slab=0.5, cell=0.25):
    """A flat floor, its texture a slab every `slab` of a tile, cut into quads of at most `cell`: the
    game lights a floor per vertex from a light over each tile's centre, so a floor needs vertices
    there (a whole tile drawn as one quad stays dark)."""
    mat = mat or FLOOR
    nx = max(1, int(round((x1 - x0) / cell)))
    ny = max(1, int(round((y1 - y0) / cell)))
    for j in range(ny):
        for i in range(nx):
            a0, a1 = x0 + (x1 - x0) * i / nx, x0 + (x1 - x0) * (i + 1) / nx
            b0, b1 = y0 + (y1 - y0) * j / ny, y0 + (y1 - y0) * (j + 1) / ny
            m.quad(mat, [(a0, b0, z), (a1, b0, z), (a1, b1, z), (a0, b1, z)], UP,
                   [((a0 + 0.25) / slab, (b0 + 0.25) / slab), ((a1 + 0.25) / slab, (b0 + 0.25) / slab),
                    ((a1 + 0.25) / slab, (b1 + 0.25) / slab), ((a0 + 0.25) / slab, (b1 + 0.25) / slab)])


def wall(m, a, b, top, bottom, n, mat=None, u0=0.0, v_top=0.0, v_bottom=1.0, scale=1.0):
    """A vertical quad from a to b (x, y), facing n."""
    mat = mat or WALL
    length = math.hypot(b[0] - a[0], b[1] - a[1]) * scale
    m.quad(mat, [(a[0], a[1], top), (b[0], b[1], top), (b[0], b[1], bottom), (a[0], a[1], bottom)], n,
           [(u0, v_top), (u0 + length, v_top), (u0 + length, v_bottom), (u0, v_bottom)])


def box(m, x0, y0, x1, y1, z_bottom, z_top, mat=None, uv=0.5):
    """A block, its four sides and its top (its bottom unseen)."""
    mat = mat or FLOOR
    sides = [((x0, y0), (x1, y0), (0, -1, 0)), ((x1, y0), (x1, y1), (1, 0, 0)), ((x1, y1), (x0, y1), (0, 1, 0)), ((x0, y1), (x0, y0), (-1, 0, 0))]
    h = abs(z_top - z_bottom) * 2
    for a, b, n in sides:
        wall(m, a, b, z_top, z_bottom, n, mat=mat, u0=0.0, v_top=0.0, v_bottom=h * uv, scale=2.0)
    m.quad(mat, [(x0, y0, z_top), (x1, y0, z_top), (x1, y1, z_top), (x0, y1, z_top)], UP,
           [(x0 * 2, y0 * 2), (x1 * 2, y0 * 2), (x1 * 2, y1 * 2), (x0 * 2, y1 * 2)])


def ring(m, cx, cy, profile, sides, mat, flutes=0, depth=0.0, v_scale=2.0):
    """A turned band about (cx, cy): `profile` (radius, z) from the bottom up. With `flutes`, the
    radius dips `depth` (a fraction) in each flute: real grooves in the geometry."""
    def rad(r, a):
        if not flutes:
            return r
        return r * (1.0 - depth * max(0.0, math.cos(a * flutes)) ** 2)
    acc = 0.0
    for k in range(len(profile) - 1):
        (r0, z0), (r1, z1) = profile[k], profile[k + 1]
        seg = math.hypot(r1 - r0, z1 - z0)
        for s in range(sides):
            a0, a1 = 2 * math.pi * s / sides, 2 * math.pi * (s + 1) / sides
            pts = [(cx + rad(r0, a0) * math.cos(a0), cy + rad(r0, a0) * math.sin(a0), z0),
                   (cx + rad(r0, a1) * math.cos(a1), cy + rad(r0, a1) * math.sin(a1), z0),
                   (cx + rad(r1, a1) * math.cos(a1), cy + rad(r1, a1) * math.sin(a1), z1),
                   (cx + rad(r1, a0) * math.cos(a0), cy + rad(r1, a0) * math.sin(a0), z1)]
            am = (a0 + a1) / 2
            # facing: out, and up or down as the band narrows or widens upward (up is -z)
            du, dr = -(z1 - z0), r1 - r0
            nr, nu = du, -dr
            ln = math.hypot(nr, nu) or 1.0
            n = (nr / ln * math.cos(am), nr / ln * math.sin(am), -nu / ln)
            u0, u1 = s / sides, (s + 1) / sides
            m.quad(mat, pts, n, [(u0, acc + seg * v_scale), (u1, acc + seg * v_scale), (u1, acc), (u0, acc)])
        acc += seg * v_scale


def lathe(m, profile, sides=20, mat_of=lambda k: FLOOR, v_scale=2.0):
    """A body turned about the z axis: `profile` (radius, z) from the bottom up; each band's material."""
    acc = 0.0
    for k in range(len(profile) - 1):
        (r0, z0), (r1, z1) = profile[k], profile[k + 1]
        seg = math.hypot(r1 - r0, z1 - z0)
        if seg < 1e-6:
            continue
        # The profile runs up the outside and over a rim into the inside: its surface faces to the
        # right of the way it runs. In (radial, up) with up = -z, the tangent (dr, du) turns to (du, -dr).
        dr, du = r1 - r0, -(z1 - z0)
        nr, nu = du, -dr
        ln = math.hypot(nr, nu)
        nr, nz = nr / ln, -nu / ln
        mat = mat_of(k)
        for s in range(sides):
            a0, a1 = 2 * math.pi * s / sides, 2 * math.pi * (s + 1) / sides
            am = (a0 + a1) / 2
            p00 = (r0 * math.cos(a0), r0 * math.sin(a0), z0)
            p01 = (r0 * math.cos(a1), r0 * math.sin(a1), z0)
            p11 = (r1 * math.cos(a1), r1 * math.sin(a1), z1)
            p10 = (r1 * math.cos(a0), r1 * math.sin(a0), z1)
            n = (nr * math.cos(am), nr * math.sin(am), nz)
            u0, u1 = s / sides * 2, (s + 1) / sides * 2
            if r0 < 1e-6:
                m.tri(mat, p00, p11, p10, n, (u0, acc), (u1, acc + seg * v_scale), (u0, acc + seg * v_scale))
            elif r1 < 1e-6:
                m.tri(mat, p00, p01, p10, n, (u0, acc), (u1, acc), (u0, acc + seg * v_scale))
            else:
                m.quad(mat, [p00, p01, p11, p10], n, [(u0, acc), (u1, acc), (u1, acc + seg * v_scale), (u0, acc + seg * v_scale)])
        acc += seg * v_scale


def disc(m, r, z, mat, sides=20, uv_scale=1.0):
    for s in range(sides):
        a0, a1 = 2 * math.pi * s / sides, 2 * math.pi * (s + 1) / sides
        p0 = (r * math.cos(a0), r * math.sin(a0), z)
        p1 = (r * math.cos(a1), r * math.sin(a1), z)
        m.tri(mat, (0, 0, z), p0, p1, UP, (0.5, 0.5), (0.5 + p0[0] * uv_scale, 0.5 + p0[1] * uv_scale), (0.5 + p1[0] * uv_scale, 0.5 + p1[1] * uv_scale))


