import asyncio, json, os, sys, time
# HTTP/3 test server (pip install aioquic). usage: h3server.py PORT CERT KEY
#   WPK_H3_MAX=N: the server allows N concurrent request streams
# QUIC on UDP PORT, with paths like tests/h2server.py: /, /expect-post, /slow,
# /stall, /204, /big, /hang, /trailers, /goaway (answer, GOAWAY, close), /rst
# (RESET_STREAM). TCP PORT serves /__hits (with max_streams: the most request
# streams open at once on one connection) and /__reset over HTTP/1.1.
from aioquic.asyncio import QuicConnectionProtocol, serve
from aioquic.h3.connection import H3_ALPN, H3Connection
from aioquic.h3.events import DataReceived, HeadersReceived
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import ProtocolNegotiated, StreamReset

hits = {}
stall = {'first': None, 'done': False}
MAX = int(os.environ.get('WPK_H3_MAX', '0') or 0)

class P(QuicConnectionProtocol):
    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        self.h3 = None
        self.reqs = {}
        if MAX:
            self._quic._local_max_streams_bidi.value = MAX
            self._quic._local_max_streams_bidi.sent = MAX

    def quic_event_received(self, ev):
        if isinstance(ev, ProtocolNegotiated) and ev.alpn_protocol in H3_ALPN:
            self.h3 = H3Connection(self._quic)
        if isinstance(ev, StreamReset):
            self.reqs.pop(ev.stream_id, None)
        if self.h3:
            for e in self.h3.handle_event(ev):
                self.h3_event(e)

    def h3_event(self, e):
        if isinstance(e, HeadersReceived) and e.stream_id not in self.reqs:
            self.reqs[e.stream_id] = [{k.decode(): v.decode() for k, v in e.headers}, bytearray()]
            hits['max_streams'] = max(hits.get('max_streams', 0), len(self.reqs))
        elif isinstance(e, DataReceived) and e.stream_id in self.reqs:
            self.reqs[e.stream_id][1].extend(e.data)
        if getattr(e, 'stream_ended', False) and e.stream_id in self.reqs:
            self.handle(e.stream_id)

    def respond(self, sid, code, body, trailers=None):
        if sid not in self.reqs or self._quic._close_event:
            return
        self.reqs.pop(sid)
        self.h3.send_headers(sid, [(b':status', str(code).encode()), (b'content-type', b'application/json'),
                                   (b'content-length', str(len(body)).encode())],
                             end_stream=not body and not trailers)
        if body:
            self.h3.send_data(sid, body, end_stream=not trailers)
        if trailers:
            self.h3.send_headers(sid, trailers, end_stream=True)
        self.transmit()

    def handle(self, sid):
        h, body = self.reqs[sid]
        path, method = h.get(':path'), h.get(':method')
        k = method + ' ' + path
        hits[k] = hits.get(k, 0) + 1
        b = b'{"ok":true,"token":"abc"}'
        loop = asyncio.get_running_loop()
        if path == '/goaway':
            self.respond(sid, 200, b)
            self.h3.send_goaway(); self.transmit()
            loop.call_later(0.05, self.close)
            return
        if path == '/rst':
            self.reqs.pop(sid)
            self._quic.reset_stream(sid, 0x102); self.transmit()   # H3_INTERNAL_ERROR
            return
        if path == '/trailers':
            return self.respond(sid, 200, b'\x00\x00\x00\x00\x00', trailers=[(b'grpc-status', b'0')])
        if path == '/204':
            return self.respond(sid, 204, b'')
        if path == '/big':
            return self.respond(sid, 200, b'x' * (1 << 20))
        if path == '/expect-post' and (method != 'POST' or bytes(body) != b'hello-wperfk' or h.get('x-test') != '1'
                                       or ':authority' not in h or 'host' in h or 'connection' in h):
            return self.respond(sid, 400, b)
        delay = {'/slow': 0.05, '/hang': 2.5}.get(path, 0)
        if path == '/stall':
            now = time.monotonic()
            if stall['first'] is None: stall['first'] = now
            if not stall['done'] and now - stall['first'] >= 1.0:
                stall['done'] = True; delay = 1.0
        if delay:
            loop.call_later(delay, self.respond, sid, 200, b)
        else:
            self.respond(sid, 200, b)

async def control(reader, writer):   # HTTP/1.1 on TCP: /__hits, /__reset
    line = (await reader.readline()).decode()
    while (await reader.readline()) not in (b'\r\n', b'\n', b''):
        pass
    if '/__reset' in line:
        hits.clear(); stall.update(first=None, done=False)
    body = json.dumps(hits).encode()
    writer.write(b'HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' % (len(body), body))
    await writer.drain(); writer.close()

async def main():
    port = int(sys.argv[1])
    cfg = QuicConfiguration(is_client=False, alpn_protocols=H3_ALPN, max_datagram_frame_size=None)
    cfg.load_cert_chain(sys.argv[2], sys.argv[3])
    await serve('127.0.0.1', port, configuration=cfg, create_protocol=P)
    srv = await asyncio.start_server(control, '127.0.0.1', port)
    async with srv:
        await srv.serve_forever()

asyncio.run(main())
