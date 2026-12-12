"""Exercise the packaged C ABI on a generated PDF. Requires Python 3, no extra packages."""
import argparse
import json
import statistics
import ctypes as c
from pathlib import Path
import struct
import sys
import tempfile
import time


def make_pdf(path, count):
    # Each page has a different number and background. Keep this test independent of Office.
    kids = ' '.join(f'{4 + 2*i} 0 R' for i in range(count))
    objects = ['<< /Type /Catalog /Pages 2 0 R >>',
               f'<< /Type /Pages /Kids [{kids}] /Count {count} >>',
               '<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>']
    for i in range(count):
        content = (f'{i/count:.3f} 0.5 0.8 rg 0 0 640 360 re f '
                   f'0 g BT /F1 48 Tf 80 150 Td (Page {i+1}) Tj ET\n')
        objects.extend(['<< /Type /Page /Parent 2 0 R /MediaBox [0 0 640 360] '
                        '/Resources << /Font << /F1 3 0 R >> >> '
                        f'/Contents {5+2*i} 0 R >>',
                        f'<< /Length {len(content)} >>\nstream\n{content}endstream'])
    data = bytearray(b'%PDF-1.4\n')
    offsets = []
    for n, obj in enumerate(objects, 1):
        offsets.append(len(data))
        data.extend(f'{n} 0 obj\n{obj}\nendobj\n'.encode())
    xref = len(data)
    data.extend(f'xref\n0 {len(objects)+1}\n0000000000 65535 f \n'.encode())
    for offset in offsets:
        data.extend(f'{offset:010d} 00000 n \n'.encode())
    data.extend((f'trailer\n<< /Size {len(objects)+1} /Root 1 0 R >>\n'
                 f'startxref\n{xref}\n%%EOF\n').encode())
    path.write_bytes(data)


class State(c.Structure):
    _fields_ = [(key, c.c_int) for key in ('page', 'pages', 'step', 'steps', 'end')]


class Frame(c.Structure):
    _fields_ = [('pixels', c.c_void_p), ('w', c.c_int), ('h', c.c_int),
                ('stride', c.c_int), ('pts', c.c_uint64)]


class Audio(c.Structure):
    _fields_ = [('samples', c.POINTER(c.c_float)), ('frames', c.c_int),
                ('channels', c.c_int), ('rate', c.c_int), ('pts', c.c_uint64)]


Video = c.CFUNCTYPE(None, c.c_void_p, c.POINTER(Frame))
Sound = c.CFUNCTYPE(None, c.c_void_p, c.POINTER(Audio))
Change = c.CFUNCTYPE(None, c.c_void_p, c.POINTER(State))
Event = c.CFUNCTYPE(None, c.c_void_p, c.c_char_p, c.c_char_p)
Image = c.CFUNCTYPE(None, c.c_void_p, c.c_int, c.c_void_p, c.c_uint32)


class Callbacks(c.Structure):
    _fields_ = [('size', c.c_uint32), ('user', c.c_void_p), ('video', Video),
                ('audio', Sound), ('state', Change), ('event', Event), ('image', Image)]


def bind(dist):
    mac = sys.platform == 'darwin'
    sdk = dist / 'sdk/bin' / ('libdoc2obs-sdk.dylib' if mac else 'doc2obs-sdk.dll')
    runtime = dist / ('doc2obs.plugin/Contents/Resources' if mac else 'data/obs-plugins/doc2obs')
    lib = c.CDLL(str(sdk))
    lib.doc_open_at.restype = c.c_void_p
    lib.doc_open_at.argtypes = [c.c_char_p, c.c_char_p] + [c.c_int]*5 + [c.POINTER(Callbacks)]
    lib.doc_next_step.argtypes = [c.c_void_p]
    lib.doc_goto.argtypes = [c.c_void_p, c.c_int, c.c_int]
    lib.doc_page_image.argtypes = [c.c_void_p] + [c.c_int]*5
    lib.doc_close.argtypes = [c.c_void_p]
    lib.doc_close.restype = None
    return lib, str(runtime).encode()


class Session:
    def __init__(self, sdk, file, page=0, probe=None):
        self.lib, runtime = sdk
        self.pos = (0, 0, 0)
        self.frames = 0
        self.errors = []
        self.image = None

        def video(_, frame):
            self.frames += 1
            if probe:
                probe.video(frame.contents)

        def audio(_, block):
            if probe:
                probe.audio(block.contents)

        def state(_, ptr):
            s = ptr.contents
            self.pos = (s.page, s.pages, s.step)

        def event(_, kind, payload):
            if probe:
                if kind == b'media':
                    probe.events.append(json.loads(payload)['event'])
                if kind == b'recovering' or (kind == b'warning' and b'browser audio capture' in payload):
                    self.errors.append(payload.decode(errors='replace'))
            if kind == b'error':
                self.errors.append(payload.decode(errors='replace'))

        def image(_, request, png, size):
            self.image = (request, c.string_at(png, size) if size else b'')

        self.cb = Callbacks(c.sizeof(Callbacks), None, Video(video), Sound(audio),
                            Change(state), Event(event), Image(image))
        self.handle = self.lib.doc_open_at(runtime, str(file).encode(), 1280, 720, 30, page, 0, c.byref(self.cb))
        if not self.handle:
            raise RuntimeError('doc_open_at failed')

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.lib.doc_close(self.handle)

    def wait(self, predicate, seconds=20):
        until = time.monotonic() + seconds
        while not predicate():
            if self.errors:
                raise RuntimeError(self.errors)
            if time.monotonic() > until:
                raise TimeoutError(f'last state {self.pos}, frames {self.frames}')
            time.sleep(.01)

    def snapshot(self, request, page, width, height):
        self.image = None
        if not self.lib.doc_page_image(self.handle, request, page, -1, width, height):
            raise RuntimeError('snapshot rejected')
        self.wait(lambda: self.image)
        actual, data = self.image
        if (actual != request or not data.startswith(b'\x89PNG\r\n\x1a\n') or
                struct.unpack('>II', data[16:24]) != (width, height)):
            raise RuntimeError(f'invalid snapshot {actual}: {len(data)} bytes')
        return data


def exercise(sdk, directory, seconds):
    bad = directory / 'broken.pptx'
    bad.write_bytes(b'not a zip')
    with Session(sdk, bad) as broken:
        broken.wait(lambda: broken.errors)
    file = directory / 'large.pdf'
    make_pdf(file, 120)
    for delay in (0, .03, .2):
        with Session(sdk, file):
            time.sleep(delay)
    with Session(sdk, file, 87) as a, Session(sdk, file, 119) as b:
        for session, page in ((a, 87), (b, 119)):
            session.wait(lambda: session.pos == (page, 120, 0) and session.frames, 120)
        if a.lib.doc_goto(a.handle, 121, 0):
            raise RuntimeError('invalid page accepted')
        if a.snapshot(1, 1, 288, 162) == a.snapshot(2, 120, 288, 162):
            raise RuntimeError('identical previews for distinct pages')
        a.snapshot(3, 60, 1280, 720)
        if a.pos[0] != 87:
            raise RuntimeError('snapshot changed live page')
        start = time.monotonic()
        jumps = images = 0
        while jumps < 120 or time.monotonic() - start < seconds:
            page = (jumps * 37) % 120 + 1
            if not a.lib.doc_goto(a.handle, page, 0):
                raise RuntimeError('jump rejected')
            a.wait(lambda: a.pos[0] == page)
            jumps += 1
            if jumps % 10 == 0:
                a.snapshot(jumps, 121-page, 288, 162)
                images += 1
            if b.pos[0] != 119 or a.errors or b.errors:
                raise RuntimeError((a.errors, b.errors, b.pos))
            if seconds:
                time.sleep(.09)
        print(f'PASS 120 pages, 2 sessions, {jumps} jumps, {images+3} images, '
              f'{a.frames} live frames, {time.monotonic()-start:.1f}s', flush=True)


class SyncProbe:
    """Measure content onsets in SDK timestamps, not Python callback arrival times."""
    def __init__(self):
        self.flashes, self.tones, self.events = [], [], []
        self.black_since = None
        self.invalid = False
        self.last_audio = 0
        self.last_tone = 0

    def video(self, f):
        if (f.w, f.h) != (1280, 720):
            self.invalid = True
            return
        # Interior of the embedded video on slide 5. Ignore the poster before playback.
        pixel = c.c_uint8.from_address(f.pixels + 360*f.stride + 860*4).value
        if 'playing' not in self.events or 'ended' in self.events:
            return
        if pixel < 80:
            if self.black_since is None:
                self.black_since = f.pts
        elif pixel > 180:
            # A flash follows sustained black. Exclude a poster during startup.
            if self.black_since is not None and f.pts - self.black_since >= 150_000_000:
                self.flashes.append(f.pts)
            self.black_since = None

    def audio(self, a):
        if a.channels != 2 or a.rate != 48000 or a.pts <= self.last_audio:
            self.invalid = True
            return
        self.last_audio = a.pts
        for i in range(a.frames):
            if abs(a.samples[i*2]) > .03:
                if a.pts - self.last_tone > 350_000_000:
                    self.tones.append(a.pts + round(i * 1e9 / a.rate))
                self.last_tone = a.pts
                break


def check_sync(sdk, file):
    live, idle = SyncProbe(), SyncProbe()
    with Session(sdk, file, 5, live) as a, Session(sdk, file, 1, idle) as b:
        a.wait(lambda: a.frames and a.pos[0] == 5, 120)
        b.wait(lambda: b.frames and b.pos[0] == 1, 120)
        time.sleep(.5)  # Allow the initial poster and media metadata to settle.
        if not a.lib.doc_next_step(a.handle):
            raise RuntimeError('play command rejected')
        start = time.monotonic()
        report = 15

        def complete():
            nonlocal report
            elapsed = time.monotonic() - start
            done = 'ended' in live.events or 'error' in live.events
            if done or elapsed >= report:
                if live.tones and live.flashes:
                    print('Latest onset delta (ms):', round((live.flashes[-1]-live.tones[-1])/1e6, 1),
                          'audio elapsed (s):', round((live.tones[-1]-live.tones[0])/1e9, 2), flush=True)
                print(f'{elapsed:.1f}s: {a.frames} frames, {len(live.tones)} tones, '
                      f'{len(live.flashes)} flashes, events {live.events}', flush=True)
                report += 15
            return done

        a.wait(complete, 90)
        if b.errors or b.pos[0] != 1 or idle.events or idle.tones or idle.invalid:
            raise RuntimeError('second session interrupted')
    if live.tones and live.flashes:
        print('First/last video minus audio (ms):',
              round((live.flashes[0]-live.tones[0])/1e6, 1),
              round((live.flashes[-1]-live.tones[-1])/1e6, 1), flush=True)
    if live.tones and live.flashes:
        span = (live.tones[-1] - live.tones[0]) / 1e9
        video_span = (live.flashes[-1] - live.flashes[0]) / 1e9
        print(f'Pulse span: sound {span:.3f}s video {video_span:.3f}s', flush=True)
        if abs(span - 59) > .25 or abs(video_span - 59) > .25:
            raise RuntimeError('Playback speed outside the real-time tolerance')
    if live.invalid or 'error' in live.events or len(live.tones) != 60 or len(live.flashes) != 60:
        raise RuntimeError(f'{len(live.tones)} tones, {len(live.flashes)} flashes, events {live.events}')
    offsets = [(v-a)/1e6 for v, a in zip(live.flashes, live.tones)]
    p95 = sorted(map(abs, offsets))[56]
    drift = statistics.median(offsets[-15:]) - statistics.median(offsets[:15])
    print(f'AV 60 pulses: median {statistics.median(offsets):.1f} ms, '
          f'p95 absolute {p95:.1f} ms, drift {drift:.1f} ms', flush=True)
    if p95 > 75 or abs(drift) > 45 or max(map(abs, offsets)) > 150:
        raise RuntimeError(f'AV sync failed: {offsets}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('dist', type=Path)
    parser.add_argument('--seconds', type=int, default=0)
    parser.add_argument('--sync', type=Path, help='PPTX created by make-media-fixture.mjs --sync')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        sdk = bind(args.dist.resolve())
        exercise(sdk, Path(folder), args.seconds)
        if args.sync:
            check_sync(sdk, args.sync.resolve())
