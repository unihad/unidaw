"""Graph of MVSep Mega 53 without the weights: dawd/launcher/mega53.onnx.gz.

Only needed to make the graph again (users and tools/fetch_ml.sh take the one
in the repo). In an empty folder outside the repo, with <repo> and the packages
in tools/export_mega53_requirements.txt:

  REL=https://github.com/ZFTurbo/Music-Source-Separation-Training/releases/download/v1.0.21
  curl -fL -o mega53.ckpt $REL/mvsep_mega_model_bs_roformer_53_stems_v1.ckpt    # checksum: unidaw-fetch-models
  curl -fL -o mega53.yaml $REL/mvsep_mega_model_bs_roformer_53_stems.yaml
  git clone https://github.com/ZFTurbo/Music-Source-Separation-Training.git msst
  git -C msst checkout 6fdad13686bb7e84d029ec66f9dbe76e65c93ebf
  MSST_DIR=msst python3 -I <repo>/tools/export_mega53.py mega53.ckpt mega53.yaml mega53.onnx
  python3 -I <repo>/tools/build_mega53_graph.py mega53.onnx mega53.ckpt <repo>/dawd/launcher/mega53.onnx.gz

The checkpoint is an uncompressed zip with the weights in half precision. ONNX
Runtime can read a tensor at an offset of any file beside the model, so the
graph only points into mega53.ckpt: users download the author's file, unidaw
ships the graph. The script fails if a weight is not in the checkpoint.
The Fourier tables of the export (34 MB) are computed in the graph.
"""
import collections, gzip, os, pickle, struct, sys, zipfile
import numpy as np
import onnx
from onnx import TensorProto as T, helper, numpy_helper

CKPT = 'mega53.ckpt'    # name beside the graph


def checkpoint_tensors(path):
    """name -> (offset in the file, shape) of the half precision tensors"""
    z = zipfile.ZipFile(path)
    pkl = next(n for n in z.namelist() if n.endswith('/data.pkl'))

    class Reader(pickle.Unpickler):    # knows only what a state dict needs
        def find_class(self, module, name):
            if name == '_rebuild_tensor_v2': return lambda st, off, size, stride, *a: (st, off, size, stride)
            if name == 'OrderedDict': return collections.OrderedDict
            if module == 'torch': return name
            raise ValueError(f'{module}.{name} in the checkpoint')

        def persistent_load(self, pid): return pid[1], pid[2]

    d = Reader(z.open(pkl)).load()
    while not isinstance(next(iter(d.values())), tuple):
        d = d[next(k for k in ('state', 'state_dict', 'model_state_dict') if k in d)]
    out = {}
    with open(path, 'rb') as f:
        for name, ((kind, key), off, size, stride) in d.items():
            if kind != 'HalfStorage': continue
            info = z.getinfo(pkl[:-len('data.pkl')] + 'data/' + key)
            assert info.compress_type == 0 and list(stride) == [int(np.prod(size[i + 1:])) for i in range(len(size))], name
            f.seek(info.header_offset + 26)
            out[name] = (info.header_offset + 30 + sum(struct.unpack('<HH', f.read(4))) + 2 * off, tuple(size))
    return out


def fourier_nodes(n_fft):
    """Nodes for the buffers fwd and inv of tools/export_mega53.py: cos and sin
    from one table of a full turn (at most 6e-8 beside the export)"""
    half, k = n_fft // 2, np.arange(n_fft // 2 + 1)
    turn = 2 * np.pi * np.arange(n_fft) / n_fft
    window = 0.5 - 0.5 * np.cos(turn)
    scale = np.where((k == 0) | (k == half), 1.0, 2.0)[:, None]
    scale_im = np.where((k == 0) | (k == half), 0.0, -2.0)[:, None]
    consts = {'dft_k': k[:, None], 'dft_n': np.arange(n_fft)[None], 'dft_size': np.int64(n_fft),
              'dft_cos': np.cos(turn), 'dft_sin': np.sin(turn), 'dft_window': window, 'dft_neg_window': -window,
              'dft_scale_re': scale / n_fft, 'dft_scale_im': scale_im / n_fft, 'dft_axis': np.array([1])}
    N = helper.make_node
    nodes = [N('Mul', ['dft_k', 'dft_n'], ['dft_kn']), N('Mod', ['dft_kn', 'dft_size'], ['dft_i']),
             N('Gather', ['dft_cos', 'dft_i'], ['dft_c']), N('Gather', ['dft_sin', 'dft_i'], ['dft_s']),
             N('Mul', ['dft_c', 'dft_window'], ['dft_fr']), N('Mul', ['dft_s', 'dft_neg_window'], ['dft_fi']),
             N('Mul', ['dft_c', 'dft_scale_re'], ['dft_cr']), N('Mul', ['dft_cr', 'dft_window'], ['dft_ir']),
             N('Mul', ['dft_s', 'dft_scale_im'], ['dft_si']), N('Mul', ['dft_si', 'dft_window'], ['dft_ii'])]
    for name, re, im in (('fwd', 'dft_fr', 'dft_fi'), ('inv', 'dft_ir', 'dft_ii')):
        nodes += [N('Concat', [re, im], [name + '_d'], axis=0), N('Cast', [name + '_d'], [name + '_f'], to=T.FLOAT),
                  N('Unsqueeze', [name + '_f', 'dft_axis'], [name])]
    return nodes, [numpy_helper.from_array(np.asarray(v), n) for n, v in consts.items()]


def main():
    export, ckpt, out = sys.argv[1:4]
    raw = np.memmap(ckpt, np.uint8, 'r')
    where = {}
    for off, shape in checkpoint_tensors(ckpt).values():
        where.setdefault((shape, raw[off:off + 2 * int(np.prod(shape))].tobytes()), off)
    m = onnx.load(export, load_external_data=False)
    g = m.graph
    data = np.memmap(export + '.data', np.uint8, 'r')

    def values(t):
        if t.data_location != T.EXTERNAL: return numpy_helper.to_array(t)
        e = {x.key: x.value for x in t.external_data}
        off = int(e.get('offset', 0))
        return data[off:off + int(e['length'])].view('<f4').reshape(tuple(t.dims))

    dims = {t.name: list(t.dims) for t in g.initializer}
    dft, keep = fourier_nodes(dims['fwd'][2])
    before = {'fwd': dft, 'inv': dft}    # nodes that make a tensor, put before its first use
    own = []
    for t in g.initializer:
        if t.name in before: continue
        a = values(t)
        with np.errstate(over='ignore'): h = a.astype('<f2')
        exact = np.array_equal(h.astype('<f4'), a)
        off = where.get((a.shape, h.tobytes())) if exact else None
        turned = off is None and exact and a.ndim == 2
        if turned: off = where.get((a.shape[::-1], h.T.tobytes()))
        if off is None:
            own.append((t.name, a))
            keep.append(numpy_helper.from_array(np.array(a), t.name))
            continue
        w = T(name=t.name + '_h', data_type=T.FLOAT16, dims=a.shape[::-1] if turned else a.shape, data_location=T.EXTERNAL)
        for k, v in (('location', CKPT), ('offset', off), ('length', h.nbytes)): w.external_data.add(key=k, value=str(v))
        keep.append(w)
        before[t.name] = [helper.make_node('Cast', [w.name], [t.name + '_t' if turned else t.name], to=T.FLOAT)]
        if turned: before[t.name].append(helper.make_node('Transpose', [t.name + '_t'], [t.name], perm=[1, 0]))
    # what is neither in the checkpoint nor computable here must not slip in
    extra = [(n, a.shape) for n, a in own if n != 'inv_env']
    assert not extra, f'not in the checkpoint: {extra[:10]}'

    nodes, done = [], set()
    for n in g.node:
        for i in n.input:
            if i in before and i not in done:
                done.update(('fwd', 'inv') if i in ('fwd', 'inv') else (i,))
                nodes += before[i]
        n.ClearField('name'); n.ClearField('doc_string')
        nodes.append(n)
    del g.node[:], g.initializer[:], g.value_info[:]
    g.node.extend(nodes); g.initializer.extend(keep)
    blob = m.SerializeToString(deterministic=True)
    with open(out, 'wb') as f, gzip.GzipFile('', 'wb', 9, f, mtime=0) as z: z.write(blob)
    print(f'{len(before) - 2} weights point into {CKPT}, own: {[n for n, _ in own]}; {len(blob)} bytes, packed {os.path.getsize(out)}')


if __name__ == '__main__':
    main()
