"""Graph of SCNet XL IHF without the weights: dawd/launcher/scnet.onnx.gz.

Only needed to make the graph again (users and tools/fetch_ml.sh take the one
in the repo). In an empty folder outside the repo, with <repo>, numpy and onnx:

  REL=https://github.com/ZFTurbo/Music-Source-Separation-Training/releases/download/v1.0.15
  curl -fL -o scnet.ckpt $REL/model_scnet_ep_36_sdr_10.0891.ckpt    # checksum: unidaw-fetch-models
  python3 -I <repo>/tools/build_scnet_graph.py scnet.ckpt <repo>/dawd/launcher/scnet.onnx.gz

The checkpoint is an uncompressed zip with the weights as float32. ONNX Runtime
can read a tensor at an offset of any file beside the model, so the graph only
points into scnet.ckpt: users download the author's file, unidaw ships the
graph. The script fails if a weight is missing, has another shape or is left
over. The Fourier tables are computed in the graph.

The graph is written here node by node after the model code
(github.com/ZFTurbo/Music-Source-Separation-Training, MIT, models/scnet at
6fdad13686bb7e84d029ec66f9dbe76e65c93ebf) with the settings of the author's
config_musdb18_scnet_xl_more_wide_v5.yaml. The dual-path layers keep the
channels last, which saves most transposes of a direct export.

Input   mix:   float32 (1, 2, 485100)      stereo, 44.1 kHz, 11 s
Output  stems: float32 (1, 4, 2, 485100)   drums, bass, other, vocals
"""
import collections, gzip, math, os, pickle, struct, sys, zipfile
import numpy as np
import onnx
from onnx import TensorProto as T, helper, numpy_helper

CKPT = 'scnet.ckpt'    # name beside the graph
LEN, N_FFT, HOP, STEMS = 485100, 4096, 1024, 4
DIMS, LAYERS = [4, 64, 128, 256], 8
BANDS = [(0.230, 1, 3), (0.370, 4, 4), (0.400, 4, 4)]    # share, stride, kernel
DEPTHS, COMPRESS = [3, 3, 3], 4


def checkpoint_tensors(path):
    """name -> (offset in the file, shape) of the float32 tensors"""
    z = zipfile.ZipFile(path)
    pkl = next(n for n in z.namelist() if n.endswith('/data.pkl'))

    class Reader(pickle.Unpickler):    # knows only what a state dict needs
        def find_class(self, module, name):
            if name == '_rebuild_tensor_v2': return lambda st, off, size, stride, *a: (st, off, size, stride)
            if name == 'OrderedDict': return collections.OrderedDict
            if module == 'torch': return name
            raise ValueError(f'{module}.{name} in the checkpoint')

        def persistent_load(self, pid): return pid[1], pid[2]

    out = {}
    with open(path, 'rb') as f:
        for name, ((kind, key), off, size, stride) in Reader(z.open(pkl)).load().items():
            info = z.getinfo(pkl[:-len('data.pkl')] + 'data/' + key)
            assert kind == 'FloatStorage' and info.compress_type == 0, name
            assert all(n == 1 or s == math.prod(size[i + 1:]) for i, (n, s) in enumerate(zip(size, stride))), name
            f.seek(info.header_offset + 26)
            out[name] = (info.header_offset + 30 + sum(struct.unpack('<HH', f.read(4))) + 4 * off, tuple(size))
    return out


class Graph:
    def __init__(self, tensors):
        self.tensors, self.used = tensors, set()
        self.nodes, self.init, self.known = [], [], {}

    def op(self, kind, *inputs, outputs=1, **attrs):
        names = [f't{len(self.nodes)}' + (f'_{i}' if i else '') for i in range(outputs)]
        self.nodes.append(helper.make_node(kind, list(inputs), names, **attrs))
        return names[0] if outputs == 1 else names

    def const(self, value, dtype=np.int64):
        a = np.asarray(value, dtype)
        key = (a.dtype.str, a.shape, a.tobytes())
        if key not in self.known:
            self.known[key] = f'c{len(self.known)}'
            self.init.append(numpy_helper.from_array(a, self.known[key]))
        return self.known[key]

    def weight(self, name, shape, dims=None, first=0, rows=None):
        """The tensor name of the checkpoint (shape = what the model expects), seen as dims; or only some rows of it"""
        offset, size = self.tensors[name]
        assert size == tuple(shape), (name, size, shape)
        self.used.add(name)
        dims = list(dims or shape)
        out = name
        if rows is not None:
            row = math.prod(shape[1:])
            offset, dims, out = offset + 4 * row * first, [rows, *shape[1:]], f'{name}:{first}'
        t = T(name=out, data_type=T.FLOAT, dims=dims, data_location=T.EXTERNAL)
        for k, v in (('location', CKPT), ('offset', offset), ('length', 4 * math.prod(dims))):
            t.external_data.add(key=k, value=str(v))
        self.init.append(t)
        return out

    def reshape(self, x, *shape): return self.op('Reshape', x, self.const(shape))
    def turn(self, x, *perm): return self.op('Transpose', x, perm=perm)
    def cut(self, x, start, end, axis): return self.op('Slice', x, self.const([start]), self.const([end]), self.const([axis]))
    def split(self, x, sizes, axis): return self.op('Split', x, self.const(sizes), outputs=len(sizes), axis=axis)

    def conv(self, x, name, shape, kind='Conv', **attrs):
        bias = shape[1] if kind == 'ConvTranspose' else shape[0]
        return self.op(kind, x, self.weight(name + '.weight', shape), self.weight(name + '.bias', (bias,)), **attrs)

    def glu(self, x, half):    # over the channels (axis 1)
        a, b = self.split(x, [half, half], 1)
        return self.op('Mul', a, self.op('Sigmoid', b))


def dft_tables(g, n, scale):
    """cos and -sin of a real DFT of size n: analysis (K, n) and synthesis (K, n, bins doubled except the first and,
    if n is even, the last), both times scale"""
    k = n // 2 + 1
    turn = 2 * np.pi * np.arange(n) / n
    both = np.full((k, 1), 2.0); both[0] = 1
    if n % 2 == 0: both[-1] = 1
    i = g.op('Mod', g.op('Mul', g.const(np.arange(k)[:, None]), g.const(np.arange(n)[None])), g.const(n))
    out = []
    for factor in (np.full((k, 1), 1.0), both):
        for table in (np.cos(turn), -np.sin(turn)):
            values = g.op('Gather', g.const(table * scale, np.float64), i)
            out.append(g.op('Cast', g.op('Mul', values, g.const(factor, np.float64)), to=T.FLOAT))
    return out


def conv_module(g, x, name, c, depth):    # x: (bins, c, frames)
    h = c // COMPRESS
    for i in range(depth):
        n = f'{name}.layers.{i}'
        y = g.op('LayerNormalization', x, g.weight(n + '.0.weight', (c,), (c, 1)), g.weight(n + '.0.bias', (c,), (c, 1)), axis=1, epsilon=1e-5)
        y = g.glu(g.conv(y, n + '.1', (2 * h, c, 3), pads=[1, 1]), h)
        y = g.conv(y, n + '.3', (h, 1, 3), pads=[1, 1], group=h)
        y = g.op('LayerNormalization', y, g.weight(n + '.4.weight', (h,), (h, 1)), g.weight(n + '.4.bias', (h,), (h, 1)), axis=1, epsilon=1e-5)
        y = g.op('Mul', y, g.op('Sigmoid', y))
        x = g.op('Add', x, g.conv(y, n + '.6', (c, h, 1)))
    return x


def encoder(g, x, index, bins, frames):
    n, cin, c = f'encoder.{index}', DIMS[index], DIMS[index + 1]
    low, mid = math.ceil(bins * BANDS[0][0]), math.ceil(bins * (BANDS[0][0] + BANDS[1][0]))
    before = [low, mid - low, bins - mid]
    parts, after = [], []
    for b, band in enumerate(g.split(x, before, 2)):
        _, stride, kernel = BANDS[b]
        pad = kernel - 1 if stride == 1 else -before[b] % stride
        after.append((before[b] + pad - kernel) // stride + 1)
        y = g.conv(band, f'{n}.SDlayer.convs.{b}', (c, cin, kernel, 1), strides=[stride, 1], pads=[pad // 2, 0, pad - pad // 2, 0])
        y = g.turn(g.reshape(y, c, after[b], frames), 1, 0, 2)
        y = g.op('Gelu', conv_module(g, y, f'{n}.conv_modules.{b}', c, DEPTHS[b]))
        parts.append(y)
    full = g.reshape(g.turn(g.op('Concat', *parts, axis=0), 1, 0, 2), 1, c, sum(after), frames)
    return g.conv(full, n + '.globalconv', (c, c, 3, 3), pads=[1, 1, 1, 1]), full, after, before


def decoder(g, x, skip, index, after, before):
    n, c = f'decoder.{index}', DIMS[len(DIMS) - 1 - index]
    out = DIMS[len(DIMS) - 2 - index] * (STEMS if index == len(DIMS) - 2 else 1)
    x = g.op('Add', x, skip)
    x = g.conv(g.op('Concat', x, x, axis=1), n + '.0.conv', (2 * c, 2 * c, 3, 3), pads=[1, 1, 1, 1])
    parts = []
    for b, band in enumerate(g.split(g.glu(x, c), after, 2)):
        _, stride, kernel = BANDS[b]
        y = g.conv(band, f'{n}.1.convtrs.{b}', (c, out, kernel, 1), kind='ConvTranspose', strides=[stride, 1])
        cut = abs(before[b] - ((after[b] - 1) * stride + kernel)) // 2
        parts.append(g.cut(y, cut, cut + before[b], 2))
    return g.op('Concat', *parts, axis=2)


def lstm(g, x, name, c):
    """Bidirectional, x and result (steps, batch, channels). PyTorch orders the gates i f c o, ONNX i o f c"""
    def gates(parts, shape):    # parts: (tensor, its shape), rows of the gates in the order of ONNX
        pieces = [g.weight(f'{name}.{p}', shape, first=a * c, rows=n * c) for p in parts for a, n in ((0, 1), (3, 1), (1, 2))]
        return g.op('Concat', *pieces, axis=0)

    w, r = (g.reshape(gates((f'weight_{k}_l0', f'weight_{k}_l0_reverse'), (4 * c, c)), 2, 4 * c, c) for k in ('ih', 'hh'))
    b = g.reshape(gates(('bias_ih_l0', 'bias_hh_l0', 'bias_ih_l0_reverse', 'bias_hh_l0_reverse'), (4 * c,)), 2, 8 * c)
    return g.op('LSTM', x, w, r, b, direction='bidirectional', hidden_size=c)    # (steps, 2, batch, c)


def dual_path(g, x, index, c, bins, frames):    # x and result: (frames, bins, c)
    for path, (steps, batch) in enumerate(((bins, frames), (frames, bins))):
        if path == 0: x = g.turn(x, 1, 0, 2)
        n = f'separation_net.dp_modules.{index}'
        y = g.op('LayerNormalization', x, g.weight(f'{n}.norm_layers.{path}.weight', (c,), (1, 1, c)),
                 g.weight(f'{n}.norm_layers.{path}.bias', (c,), (1, 1, c)), axis=0, epsilon=1e-5)
        y = lstm(g, y, f'{n}.lstm_layers.{path}', c)
        y = g.reshape(g.turn(y, 0, 2, 1, 3), steps * batch, 2 * c)
        y = g.op('Gemm', y, g.weight(f'{n}.linear_layers.{path}.weight', (c, 2 * c)), g.weight(f'{n}.linear_layers.{path}.bias', (c,)), transB=1)
        x = g.op('Add', x, g.reshape(y, steps, batch, c))
        if path == 0: x = g.turn(x, 1, 0, 2)
    return x


def build(tensors):
    g = Graph(tensors)
    bins = N_FFT // 2 + 1
    pad = HOP - LEN % HOP
    if (LEN + pad) // HOP % 2 == 0: pad += HOP
    size = LEN + pad
    frames = 1 + size // HOP    # even: the time axis goes through a real DFT too
    half = N_FFT // 2

    # STFT, no window, scaled by 1 / sqrt(n)
    fr, fi, ir, ii = (g.op('Unsqueeze', t, g.const([1])) for t in dft_tables(g, N_FFT, N_FFT ** -0.5))
    analysis, synthesis = g.op('Concat', fr, fi, axis=0), g.op('Concat', ir, ii, axis=0)
    x = g.op('Pad', g.reshape('mix', 2, 1, LEN), g.const([0, 0, 0, 0, 0, pad]))
    x = g.op('Pad', x, g.const([0, 0, half, 0, 0, half]), mode='reflect')
    x = g.op('Conv', x, analysis, strides=[HOP])    # (2, re + im, frames)
    x = g.reshape(x, 1, 4, bins, frames)

    skips = []
    for i in range(len(DIMS) - 1):
        x, skip, after, before = encoder(g, x, i, bins, frames)
        skips.append((skip, after, before))
        bins = sum(after)

    # Dual path; between the layers the time axis goes to its DFT and back
    c, waves = DIMS[-1], frames // 2 + 1
    fr, fi, ir, ii = dft_tables(g, frames, frames ** -0.5)
    ir, ii = g.turn(ir, 1, 0), g.turn(ii, 1, 0)
    x = g.turn(g.reshape(x, c, bins, frames), 2, 1, 0)
    for i in range(LAYERS):
        if i % 2 == 0:
            x = g.reshape(dual_path(g, x, i, c, bins, frames), frames, bins * c)
            x = g.op('Concat', *(g.reshape(g.op('MatMul', t, x), waves, bins, c) for t in (fr, fi)), axis=2)
        else:
            re, im = g.split(dual_path(g, x, i, 2 * c, bins, waves), [c, c], 2)
            re, im = (g.op('MatMul', t, g.reshape(p, waves, bins * c)) for t, p in ((ir, re), (ii, im)))
            x = g.reshape(g.op('Add', re, im), frames, bins, c)
    x = g.reshape(g.turn(x, 2, 1, 0), 1, c, bins, frames)

    for i in range(len(DIMS) - 1):
        x = decoder(g, x, skips[-1 - i][0], i, *skips[-1 - i][1:])

    # Inverse STFT; every sample lies in four frames, the first HOP in three
    # (the last HOP too, but that one is cut off with the padding)
    assert LEN <= size - HOP
    x = g.reshape(x, 2 * STEMS, 2 * (N_FFT // 2 + 1), frames)
    x = g.op('ConvTranspose', x, synthesis, strides=[HOP], pads=[half, half])
    a = g.op('Mul', g.cut(x, 0, HOP, 2), g.const(1 / 3, np.float32))
    b = g.op('Mul', g.cut(x, HOP, LEN, 2), g.const(1 / 4, np.float32))
    g.nodes.append(helper.make_node('Reshape', [g.op('Concat', a, b, axis=2), g.const([1, STEMS, 2, LEN])], ['stems']))

    left = set(tensors) - g.used
    assert not left, f'not used: {sorted(left)[:10]}'
    io = [helper.make_tensor_value_info(n, T.FLOAT, s) for n, s in (('mix', [1, 2, LEN]), ('stems', [1, STEMS, 2, LEN]))]
    graph = helper.make_graph(g.nodes, 'scnet', io[:1], io[1:], g.init)
    return helper.make_model(graph, opset_imports=[helper.make_opsetid('', 20)], ir_version=10, producer_name='unidaw')


def main():
    ckpt, out = sys.argv[1:3]
    tensors = checkpoint_tensors(ckpt)
    blob = build(tensors).SerializeToString(deterministic=True)
    with open(out, 'wb') as f, gzip.GzipFile('', 'wb', 9, f, mtime=0) as z: z.write(blob)
    print(f'{len(tensors)} tensors point into {CKPT}; {len(blob)} bytes, packed {os.path.getsize(out)}')


if __name__ == '__main__':
    main()
