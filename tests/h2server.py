import asyncio, json, os, ssl, sys, time
# HTTP/2 test server (pip install h2). usage: h2server.py PORT [CERT KEY]
#   no CERT: h2c (prior knowledge); with CERT: TLS, ALPN h2 (WPK_ALPN=http/1.1: refuses h2)
#   WPK_H2_MAX=N: SETTINGS_MAX_CONCURRENT_STREAMS
# Paths like tests/server.py: /, /expect-post, /slow, /stall, /204, /big, /__hits,
# /__reset, plus /goaway (answer, then GOAWAY and a lingering close), /rst (RST_STREAM),
# /trailers (gRPC-style trailers). /__hits also reports max_streams: the most
# streams seen open at once on one connection.
import h2.config, h2.connection, h2.events, h2.exceptions, h2.settings, h2.errors

hits = {}
stall = {'first': None, 'done': False}
MAX = int(os.environ.get('WPK_H2_MAX', '0') or 0)

class P(asyncio.Protocol):
    def connection_made(self, t):
        self.t = t
        self.open = 0
        self.closing = False
        self.reqs = {}
        cfg = h2.config.H2Configuration(client_side=False, header_encoding='utf-8')
        self.c = h2.connection.H2Connection(config=cfg)
        if MAX:
            self.c.local_settings = h2.settings.Settings(client=False, initial_values={
                h2.settings.SettingCodes.MAX_CONCURRENT_STREAMS: MAX})
        self.c.initiate_connection()
        self.flush()

    def flush(self):
        data = self.c.data_to_send()
        if data and not self.t.is_closing():
            self.t.write(data)

    def data_received(self, data):
        if self.closing:
            return
        try:
            events = self.c.receive_data(data)
        except h2.exceptions.ProtocolError:
            self.flush(); self.t.close(); return
        for ev in events:
            if isinstance(ev, h2.events.RequestReceived):
                self.reqs[ev.stream_id] = (dict(ev.headers), bytearray())
                self.open += 1
                hits['max_streams'] = max(hits.get('max_streams', 0), self.open)
            elif isinstance(ev, h2.events.DataReceived):
                if ev.stream_id in self.reqs:
                    self.reqs[ev.stream_id][1].extend(ev.data)
                self.c.acknowledge_received_data(ev.flow_controlled_length, ev.stream_id)
            elif isinstance(ev, h2.events.StreamEnded):
                self.handle(ev.stream_id)
            elif isinstance(ev, h2.events.StreamReset):
                if self.reqs.pop(ev.stream_id, None) is not None:
                    self.open -= 1
            if self.closing:
                break
        self.flush()

    def respond(self, sid, code, body, extra=(), trailers=None):
        if self.closing or sid not in self.reqs:
            return
        self.reqs.pop(sid)
        self.open -= 1
        try:
            self.c.send_headers(sid, [(':status', str(code)), ('content-type', 'application/json'),
                                      ('content-length', str(len(body)))] + list(extra),
                                end_stream=not body and not trailers)
            if body:
                self.send_body(sid, body, not trailers)
            if trailers:
                self.c.send_headers(sid, trailers, end_stream=True)
        except h2.exceptions.StreamClosedError:
            pass
        self.flush()

    def send_body(self, sid, body, end):
        # within flow control; the client opens large windows, this covers the rest
        while body:
            n = min(len(body), self.c.local_flow_control_window(sid), self.c.max_outbound_frame_size)
            if n <= 0:
                asyncio.get_running_loop().call_later(0.01, self.send_body, sid, body, end); return
            self.c.send_data(sid, body[:n], end_stream=end and n == len(body))
            body = body[n:]
        self.flush()

    def handle(self, sid):
        h, body = self.reqs[sid]
        path, method = h.get(':path'), h.get(':method')
        if path == '/__hits':
            return self.respond(sid, 200, json.dumps(hits).encode())
        if path == '/__reset':
            hits.clear(); stall.update(first=None, done=False)
            return self.respond(sid, 200, b'{}')
        k = method + ' ' + path
        hits[k] = hits.get(k, 0) + 1
        b = b'{"ok":true,"token":"abc"}'
        if path == '/goaway':
            self.respond(sid, 200, b)
            self.c.close_connection(error_code=h2.errors.ErrorCodes.NO_ERROR, last_stream_id=sid)
            self.flush(); self.closing = True
            # Lingering close, as nginx does: half-close and drop what the client
            # still sends until it hangs up. close() with unread data would send an
            # RST, which can beat the GOAWAY to the client (a write error there).
            if self.t.can_write_eof(): self.t.write_eof()
            else: self.t.close()
            return
        if path == '/rst':
            self.reqs.pop(sid); self.open -= 1
            self.c.reset_stream(sid, error_code=h2.errors.ErrorCodes.INTERNAL_ERROR); return
        if path == '/trailers':
            return self.respond(sid, 200, b'\x00\x00\x00\x00\x00', trailers=[('grpc-status', '0')])
        if path == '/204':
            return self.respond(sid, 204, b'')
        if path == '/big':
            return self.respond(sid, 200, b'x' * (1 << 20))
        if path == '/expect-post' and (method != 'POST' or bytes(body) != b'hello-wperfk' or h.get('x-test') != '1'
                                       or ':authority' not in h or 'host' in h or 'connection' in h):
            return self.respond(sid, 400, b)
        delay = 0
        if path == '/slow':
            delay = 0.05
        if path == '/hang':
            delay = 2.5
        if path == '/stall':
            now = time.monotonic()
            if stall['first'] is None: stall['first'] = now
            if not stall['done'] and now - stall['first'] >= 1.0:
                stall['done'] = True; delay = 1.0
        if delay:
            asyncio.get_running_loop().call_later(delay, self.respond, sid, 200, b)
        else:
            self.respond(sid, 200, b)

async def main():
    ctx = None
    if len(sys.argv) > 2:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(sys.argv[2], sys.argv[3])
        ctx.set_alpn_protocols([os.environ.get('WPK_ALPN', 'h2')])
    srv = await asyncio.get_running_loop().create_server(P, '127.0.0.1', int(sys.argv[1]), ssl=ctx,
                                                         reuse_address=True, backlog=1024)
    async with srv:
        await srv.serve_forever()

asyncio.run(main())
