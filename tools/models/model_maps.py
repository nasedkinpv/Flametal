#!/usr/bin/env python3
# A finished model's surface pictures (the maps stage of a skinned creature mod; mods/MODELS.md): its
# designer's normal map, roughness and metallic, and an occlusion map, put into the .glb the game reads - everything else
# in it (its mesh, skin, moves) left byte for byte as it was. For a model whose moves were made from its prepared base
# (prepare_model.py keeps the pictures now, so a model made afresh has them already) and for one made before it did.
#   python3 tools/models/model_maps.py MODEL.glb OUT.glb [--source DESIGNER.glb] [--ao AO.png] [--max-maps 1024]
#       [--base source --max-texture 2048 --gamma 1.0 --brighten 1.0]
# --source: the designer's own file (the export the model was prepared from): its normalTexture, its
#   metallicRoughnessTexture (glTF's: green roughness, blue metallic) and its occlusionTexture, if it has one. Its UVs
#   must be the model's (prepare_model.py and the rig and move tools keep them; checked here). Without it: the
#   model's own maps (made since prepare_model.py keeps them), put together with --ao.
# --ao: an occlusion map made from the model (bake_ao.py): grey, white open, dark in its creases; it takes the red of the
#   surface map, as glTF packs them (occlusionTexture and metallicRoughnessTexture one picture).
# --max-maps: the normal and surface maps no larger than this (a creature is a few hundred pixels on the screen).
# --vertex-ao AO.json: an occlusion a vertex (bake_ao.py --vertex), as the attribute _OCCLUSION (glTF's way for one of
#   an application's own; a viewer leaves it): for a model whose UVs overlap or mirror, where a picture cannot hold it.
#   --drop-ao takes a picture's occlusion out again (the red of its surface map white).
# --check-uv: how much of the UV layout overlaps or is mirrored, and nothing else.
# --base source: its base colour taken again from the designer's file (--max-texture, --gamma, --brighten as
#   prepare_model.py's): a model whose colours were lifted for want of light gets them back as they were made.
import argparse, io, json, struct, sys
import numpy as np
from PIL import Image


def read_glb(path):
    b = open(path, 'rb').read()
    if b[:4] != b'glTF': sys.exit(f"{path}: not a binary glTF")
    n = struct.unpack_from('<I', b, 12)[0]
    j = json.loads(b[20:20 + n])
    rest = 20 + n
    binary = b''
    if rest + 8 <= len(b):
        m, kind = struct.unpack_from('<II', b, rest)
        if kind == 0x004E4942: binary = b[rest + 8: rest + 8 + m]
    return j, bytearray(binary)


def image_of(j, binary, index):
    im = j['images'][index]
    bv = j['bufferViews'][im['bufferView']]
    start = bv.get('byteOffset', 0)
    return Image.open(io.BytesIO(bytes(binary[start:start + bv['byteLength']])))


def uvs(j, binary):
    out = []
    for m in j['meshes']:
        for p in m['primitives']:
            a = j['accessors'][p['attributes']['TEXCOORD_0']]
            bv = j['bufferViews'][a['bufferView']]
            stride = bv.get('byteStride', 8) // 4
            arr = np.frombuffer(bytes(binary), dtype=np.float32, count=a['count'] * stride,
                                offset=bv.get('byteOffset', 0) + a.get('byteOffset', 0)).reshape(-1, stride)[:, :2]
            out.append(arr)
    return np.concatenate(out)


def check_uv(j, binary, S=1024):
    """Texels of the UV layout covered by more than one triangle, triangles mirrored against the rest."""
    cover = np.zeros((S, S), np.int32)
    mirrored = total = 0
    for m in j['meshes']:
        for p in m['primitives']:
            def acc(i, w):
                a = j['accessors'][i]; bv = j['bufferViews'][a['bufferView']]
                comp = {5126: np.float32, 5125: np.uint32, 5123: np.uint16, 5121: np.uint8}[a['componentType']]
                size = np.dtype(comp).itemsize; stride = bv.get('byteStride', size * w) // size
                return np.frombuffer(bytes(binary), dtype=comp, count=a['count'] * stride,
                                     offset=bv.get('byteOffset', 0) + a.get('byteOffset', 0)).reshape(-1, stride)[:, :w].astype(np.float64)
            P, N, UV = acc(p['attributes']['POSITION'], 3), acc(p['attributes']['NORMAL'], 3), acc(p['attributes']['TEXCOORD_0'], 2)
            I = acc(p['indices'], 1).astype(int).reshape(-1, 3)
            sides = []
            for a_, b_, c_ in I:
                ua, ub, uc = UV[a_] * S, UV[b_] * S, UV[c_] * S
                area = (ub[0] - ua[0]) * (uc[1] - ua[1]) - (uc[0] - ua[0]) * (ub[1] - ua[1])
                if abs(area) < 1e-9 or min(ua.min(), ub.min(), uc.min()) < 0 or max(ua.max(), ub.max(), uc.max()) > S: continue
                fn = np.cross(P[b_] - P[a_], P[c_] - P[a_])
                sides.append((area < 0) != (np.dot(fn, N[a_] + N[b_] + N[c_]) < 0)); total += 1
                x0, x1 = int(np.floor(min(ua[0], ub[0], uc[0]))), int(min(S - 1, np.ceil(max(ua[0], ub[0], uc[0]))))
                y0, y1 = int(np.floor(min(ua[1], ub[1], uc[1]))), int(min(S - 1, np.ceil(max(ua[1], ub[1], uc[1]))))
                ys, xs = np.mgrid[y0:y1 + 1, x0:x1 + 1]
                w1 = ((xs + 0.5 - ua[0]) * (uc[1] - ua[1]) - (uc[0] - ua[0]) * (ys + 0.5 - ua[1])) / area
                w2 = ((ub[0] - ua[0]) * (ys + 0.5 - ua[1]) - (xs + 0.5 - ua[0]) * (ub[1] - ua[1])) / area
                inside = (w1 >= 0) & (w2 >= 0) & (w1 + w2 <= 1)
                cover[ys[inside], xs[inside]] += 1
            if sides: mirrored += min(sum(sides), len(sides) - sum(sides))
    covered = (cover > 0).sum()
    print(f"UV at {S}: {covered / S / S:.1%} of the picture used, {(cover > 1).sum() / max(covered, 1):.2%} of that overlapping, "
          f"{mirrored / max(total, 1):.1%} of the triangles mirrored")


def smaller(img, size, normal=False):
    """No larger than `size` a side; a normal map averaged and its vectors made whole again."""
    w, h = img.size
    k = max(w, h) / size
    if k <= 1: return img
    target = (max(1, round(w / k)), max(1, round(h / k)))
    if not normal: return img.resize(target, Image.LANCZOS)
    a = np.asarray(img.convert('RGB')).astype(np.float32) / 127.5 - 1.0
    f = int(k) if float(int(k)) == k else 0
    if f:  # whole steps: the mean of each block
        a = a.reshape(h // f, f, w // f, f, 3).mean(axis=(1, 3))
    else:
        a = np.stack([np.asarray(Image.fromarray(((a[..., c] + 1) * 127.5).astype(np.uint8)).resize(target, Image.BILINEAR),
                                 np.float32) / 127.5 - 1.0 for c in range(3)], -1)
    a /= np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-6)
    return Image.fromarray(np.clip((a + 1) * 127.5 + 0.5, 0, 255).astype(np.uint8), 'RGB')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('model'); ap.add_argument('out')
    ap.add_argument('--source'); ap.add_argument('--ao'); ap.add_argument('--max-maps', type=int, default=1024)
    ap.add_argument('--base', choices=['keep', 'source'], default='keep')
    ap.add_argument('--max-texture', type=int, default=2048)
    ap.add_argument('--gamma', type=float, default=1.0); ap.add_argument('--brighten', type=float, default=1.0)
    ap.add_argument('--vertex-ao'); ap.add_argument('--drop-ao', action='store_true'); ap.add_argument('--check-uv', action='store_true')
    a = ap.parse_args()
    j, binary = read_glb(a.model)
    if a.check_uv:
        check_uv(j, binary)
        return
    if len(j.get('materials', [])) == 0: sys.exit("the model has no material")
    src, srcbin = j, bytearray(binary)  # no --source: the model's own maps (from prepare_model.py), an occlusion map added
    srcmat = dict(j['materials'][0])
    if a.source:
        src, srcbin = read_glb(a.source)
        srcmat = src['materials'][0]
        mine, theirs = uvs(j, binary), uvs(src, srcbin)
        known = {tuple(x) for x in np.round(theirs, 4)}
        share = sum(tuple(x) in known for x in np.round(mine, 4)) / max(len(mine), 1)
        print(f"UV: {share:.1%} of the model's UVs are the source's")
        if share < 0.9: sys.exit("the source's UVs are not the model's: its pictures would not fit")

    def src_image(texinfo):
        return image_of(src, srcbin, src['textures'][texinfo['index']]['source'])

    def add_image(img, name):
        buf = io.BytesIO(); img.save(buf, 'PNG', optimize=True)
        data = buf.getvalue()
        while len(binary) % 4: binary.append(0)
        j['bufferViews'].append({'buffer': 0, 'byteOffset': len(binary), 'byteLength': len(data)})
        binary.extend(data)
        j.setdefault('images', []).append({'bufferView': len(j['bufferViews']) - 1, 'mimeType': 'image/png', 'name': name})
        sampler = j['textures'][0].get('sampler', 0) if j.get('textures') else None
        tex = {'source': len(j['images']) - 1}
        if sampler is not None: tex['sampler'] = sampler
        j.setdefault('textures', []).append(tex)
        print(f"{name}: {img.size[0]}x{img.size[1]}, {len(data) / 1048576:.1f} MB")
        return len(j['textures']) - 1

    normal = orm = None
    if 'normalTexture' in srcmat:
        normal = smaller(src_image(srcmat['normalTexture']), a.max_maps, normal=True)
    pbr = srcmat.get('pbrMetallicRoughness', {})
    surface = smaller(src_image(pbr['metallicRoughnessTexture']).convert('RGB'), a.max_maps) if 'metallicRoughnessTexture' in pbr else None
    occlusion = None
    if a.drop_ao:
        for m in j['materials']: m.pop('occlusionTexture', None)
        srcmat.pop('occlusionTexture', None)
    if a.ao:
        occlusion = Image.open(a.ao).convert('L')
    elif 'occlusionTexture' in srcmat:
        occlusion = src_image(srcmat['occlusionTexture']).convert('RGB').split()[0]
    if surface is not None or occlusion is not None:
        size = surface.size if surface is not None else smaller(occlusion, a.max_maps).size
        r = occlusion.resize(size, Image.LANCZOS) if occlusion is not None else Image.new('L', size, 255)
        if surface is not None: _, g, b = surface.split()
        else: g, b = Image.new('L', size, 255), Image.new('L', size, 0)  # roughness 1 (the factor's), no metal
        orm = Image.merge('RGB', (r, g, b))

    for m in j['materials']:
        p = m.setdefault('pbrMetallicRoughness', {})
        if a.base == 'source' and a.source and 'baseColorTexture' in pbr:
            base = smaller(src_image(pbr['baseColorTexture']).convert('RGBA'), a.max_texture)
            if a.gamma != 1.0 or a.brighten != 1.0:
                px = np.asarray(base).astype(np.float32) / 255.0
                px[..., :3] = np.clip(np.power(px[..., :3], 1.0 / a.gamma) * a.brighten, 0, 1)
                base = Image.fromarray((px * 255 + 0.5).astype(np.uint8), 'RGBA')
            if base.getextrema()[3] == (255, 255): base = base.convert('RGB')
            p['baseColorTexture'] = {'index': add_image(base, 'base colour')}
    if normal is not None:
        index = add_image(normal, 'normal')
        for m in j['materials']:
            m['normalTexture'] = {'index': index}
            if 'scale' in srcmat.get('normalTexture', {}): m['normalTexture']['scale'] = srcmat['normalTexture']['scale']
    if orm is not None:
        index = add_image(orm, 'occlusion roughness metallic')
        for m in j['materials']:
            p = m.setdefault('pbrMetallicRoughness', {})
            p['metallicRoughnessTexture'] = {'index': index}
            p['metallicFactor'] = pbr.get('metallicFactor', 1.0) if surface is not None else 0.0
            p['roughnessFactor'] = pbr.get('roughnessFactor', 1.0) if surface is not None else p.get('roughnessFactor', 1.0)
            if occlusion is not None: m['occlusionTexture'] = {'index': index}
    if a.vertex_ao:  # the occlusion a vertex, by its place
        import json as js
        rows = np.array(js.load(open(a.vertex_ao))['vertices'], np.float64)
        found = total = 0
        for m in j['meshes']:
            for p in m['primitives']:
                acc = j['accessors'][p['attributes']['POSITION']]
                bv = j['bufferViews'][acc['bufferView']]
                stride = bv.get('byteStride', 12) // 4
                P = np.frombuffer(bytes(binary), dtype=np.float32, count=acc['count'] * stride,
                                  offset=bv.get('byteOffset', 0) + acc.get('byteOffset', 0)).reshape(-1, stride)[:, :3]
                ao = np.ones(len(P), np.float32)
                for at in range(0, len(P), 512):  # the nearest baked vertex, within a millimetre's worth (1e-3)
                    d = ((P[at:at + 512, None, :].astype(np.float64) - rows[None, :, :3]) ** 2).sum(-1)
                    near = d.argmin(1)
                    ok = d[np.arange(len(near)), near] < 1e-6
                    ao[at:at + 512][ok] = rows[near[ok], 3]
                    found += int(ok.sum())
                total += len(P)
                while len(binary) % 4: binary.append(0)
                j['bufferViews'].append({'buffer': 0, 'byteOffset': len(binary), 'byteLength': ao.nbytes})
                binary.extend(ao.tobytes())
                j['accessors'].append({'bufferView': len(j['bufferViews']) - 1, 'componentType': 5126, 'count': len(ao), 'type': 'SCALAR'})
                p['attributes']['_OCCLUSION'] = len(j['accessors']) - 1
        print(f"_OCCLUSION: {found} of {total} vertices found in {a.vertex_ao}")
        if found < 0.95 * total: sys.exit("the occlusion's vertices are not the model's (its places differ)")
    # A picture no material names any more (a base colour taken again) goes, with its texture and its bytes; the
    # buffer is laid out again in the order it was, so what stays is as it was.
    named = set()
    for m in j['materials']:
        for info in (m.get('normalTexture'), m.get('occlusionTexture'), m.get('emissiveTexture'),
                     m.get('pbrMetallicRoughness', {}).get('baseColorTexture'), m.get('pbrMetallicRoughness', {}).get('metallicRoughnessTexture')):
            if info: named.add(info['index'])
    keep_tex = sorted(named)
    tex_at = {old: new for new, old in enumerate(keep_tex)}
    keep_img = sorted({j['textures'][t]['source'] for t in keep_tex})
    img_at = {old: new for new, old in enumerate(keep_img)}
    j['textures'] = [dict(j['textures'][t], source=img_at[j['textures'][t]['source']]) for t in keep_tex]
    j['images'] = [j['images'][i] for i in keep_img]
    for m in j['materials']:
        for info in (m.get('normalTexture'), m.get('occlusionTexture'), m.get('emissiveTexture'),
                     m.get('pbrMetallicRoughness', {}).get('baseColorTexture'), m.get('pbrMetallicRoughness', {}).get('metallicRoughnessTexture')):
            if info: info['index'] = tex_at[info['index']]
    views = sorted({acc['bufferView'] for acc in j['accessors'] if 'bufferView' in acc} | {im['bufferView'] for im in j['images']},
                   key=lambda v: j['bufferViews'][v].get('byteOffset', 0))
    packed, view_at, views_out = bytearray(), {}, []
    for v in views:
        bv = dict(j['bufferViews'][v])
        start = bv.get('byteOffset', 0)
        while len(packed) % 4: packed.append(0)
        chunk = binary[start:start + bv['byteLength']]
        bv['byteOffset'] = len(packed)
        packed.extend(chunk)
        view_at[v] = len(views_out)
        views_out.append(bv)
    for acc in j['accessors']:
        if 'bufferView' in acc: acc['bufferView'] = view_at[acc['bufferView']]
    for im in j['images']: im['bufferView'] = view_at[im['bufferView']]
    j['bufferViews'] = views_out
    binary = packed
    used = j['images']
    j['buffers'] = [{'byteLength': len(binary)}]
    text = json.dumps(j, separators=(',', ':')).encode()
    text += b' ' * ((4 - len(text) % 4) % 4)
    while len(binary) % 4: binary.append(0)
    total = 12 + 8 + len(text) + 8 + len(binary)
    with open(a.out, 'wb') as f:
        f.write(struct.pack('<III', 0x46546C67, 2, total))
        f.write(struct.pack('<II', len(text), 0x4E4F534A)); f.write(text)
        f.write(struct.pack('<II', len(binary), 0x004E4942)); f.write(binary)
    print(f"{a.out}: {total / 1048576:.1f} MB ({len(used)} pictures)")


if __name__ == '__main__':
    main()
