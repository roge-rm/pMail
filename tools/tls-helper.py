#!/usr/bin/env python3
"""A Linux stand-in for Pollen's TLS helper, for testing pMail.

Usage: tls-helper.py [--listen ADDR] [--port N] [--refuse CODE] [--reset]
                     [--pair ID:KEY ...] [--psk-port N]
       tls-helper.py --front HOST:PORT --cert PEM --key PEM [--listen ADDR] [--port N]

The client opens plain TCP and sends "TLS1 host port\\r\\n" (300 bytes at
most, within 10 s). The helper connects to host:port over TLS, checking the
certificate against the system store and sending SNI, and answers "OK\\r\\n"
or "ERR <code> <text>\\r\\n" and closes. After OK it passes raw bytes both
ways. A clean close is FIN, an error RST. Up to 3 sessions, closed after
30 minutes with no traffic.

--port 0 picks a free port and prints it ("listening on ADDR:PORT").
--refuse CODE answers every request with ERR CODE, --reset sends OK and
then resets the connection, so pMail's error messages can be tried.

With --pair it also listens on --psk-port (default 4444) for Pollen's
secure IR link: TLS 1.3 with a pre-shared key, the identity and the
26-character base32 pairing key from --pair (more than one can be given),
psk_ke and psk_dhe_ke, ChaCha20-Poly1305 as pMail offers it, and session
tickets. Inside it the same TLS1 protocol. This is OpenSSL, not Pollen's
mbedTLS, so ticket details differ (it sends tickets after the handshake
and 2 even on a resumption); host/pskserver is the closer stand-in.

--front is something else: a TLS server with the certificate and key given,
passing the plain bytes to HOST:PORT, so pMail's TLS on the device can reach
imap-fake.py or smtp-fake.py run with --plain, as if they were Gmail.
"""
import argparse, asyncio, base64, errno, socket, ssl, struct, sys, time

CODES = ('OFF', 'BUSY', 'BADREQ', 'DNS', 'CONNECT', 'TIMEOUT', 'CLOCK', 'CERT', 'TLS', 'NOWIFI')
LINE_MAX = 300
REQUEST_WAIT = 10
CONNECT_WAIT = 15
# Whole lookup, connect and handshake; under pMail's 60 s wait for the reply.
TOTAL_WAIT = 40
# Certificates can't be checked with a clock before this (2024-01-01).
CLOCK_MIN = 1704067200


class Refused(Exception):
    def __init__(self, code, text):
        super().__init__(text)
        self.code = code
        self.text = text


def log(msg):
    print(time.strftime('%H:%M:%S'), msg, flush=True)


def rst(writer):
    """Closes with RST instead of FIN."""
    sock = writer.get_extra_info('socket')
    if sock is not None:
        try:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
        except OSError:
            pass
    writer.transport.abort()


class Helper:
    def __init__(self, args):
        self.args = args
        self.sessions = 0
        self.next_id = 1
        self.ctx = ssl.create_default_context()
        self.ctx.minimum_version = ssl.TLSVersion.TLSv1_2

    async def read_request(self, reader):
        try:
            line = await asyncio.wait_for(reader.readuntil(b'\n'), REQUEST_WAIT)
        except asyncio.TimeoutError:
            raise Refused('BADREQ', 'no request in 10 s')
        except asyncio.LimitOverrunError:
            raise Refused('BADREQ', 'request too long')
        except asyncio.IncompleteReadError:
            raise Refused('BADREQ', 'closed before the request ended')
        if len(line) > LINE_MAX or not line.endswith(b'\r\n'):
            raise Refused('BADREQ', 'request must be one line under 300 bytes ending in CR LF')
        parts = line[:-2].split(b' ')
        if len(parts) != 3 or parts[0] != b'TLS1':
            raise Refused('BADREQ', 'expected TLS1 host port')
        try:
            host = parts[1].decode('ascii')
            port = int(parts[2])
        except (UnicodeDecodeError, ValueError):
            raise Refused('BADREQ', 'bad host or port')
        if not host or not 0 < port < 65536 or not parts[2].isdigit():
            raise Refused('BADREQ', 'bad host or port')
        return host, port

    async def connect(self, host, port):
        """TCP then TLS to host:port, with errors as Refused."""
        loop = asyncio.get_running_loop()
        try:
            infos = await asyncio.wait_for(
                loop.getaddrinfo(host, port, type=socket.SOCK_STREAM), CONNECT_WAIT)
        except asyncio.TimeoutError:
            raise Refused('DNS', 'name lookup timed out')
        except socket.gaierror as e:
            raise Refused('DNS', f'{host} not found ({e.strerror})')
        sock = None
        last = None
        for family, kind, proto, _, addr in infos:
            s = socket.socket(family, kind, proto)
            s.setblocking(False)
            try:
                await asyncio.wait_for(loop.sock_connect(s, addr), CONNECT_WAIT)
                sock = s
                break
            except asyncio.TimeoutError:
                last = Refused('TIMEOUT', f'no answer from {host}:{port}')
            except OSError as e:
                if e.errno in (errno.ENETUNREACH, errno.ENETDOWN):
                    last = Refused('NOWIFI', 'no network')
                else:
                    last = Refused('CONNECT', f'{host}:{port}: {e.strerror}')
            s.close()
        if sock is None:
            raise last or Refused('DNS', f'{host} has no address')
        if time.time() < CLOCK_MIN:
            sock.close()
            raise Refused('CLOCK', 'clock not set')
        try:
            return await asyncio.wait_for(asyncio.open_connection(
                sock=sock, ssl=self.ctx, server_hostname=host,
                ssl_handshake_timeout=CONNECT_WAIT), CONNECT_WAIT + 1)
        except asyncio.TimeoutError:
            sock.close()
            raise Refused('TIMEOUT', 'TLS handshake timed out')
        except ssl.SSLCertVerificationError as e:
            sock.close()
            raise Refused('CERT', e.verify_message or 'certificate check failed')
        except ssl.SSLError as e:
            sock.close()
            raise Refused('TLS', e.reason or str(e))
        except OSError as e:
            sock.close()
            raise Refused('TLS', f'handshake failed: {e.strerror or e}')

    async def pump(self, cr, cw, sr, sw, stats):
        """Raw bytes both ways until one side closes. Returns how it ended."""
        last = [time.monotonic()]
        idle = self.args.idle

        async def copy(src, dst, key):
            while True:
                data = await src.read(16384)
                if not data:
                    return key + ' closed'
                last[0] = time.monotonic()
                stats[key] += len(data)
                dst.write(data)
                await dst.drain()

        async def watchdog():
            while True:
                left = last[0] + idle - time.monotonic()
                if left <= 0:
                    return 'idle'
                await asyncio.sleep(min(left, 30))

        tasks = [asyncio.create_task(copy(cr, sw, 'client')),
                 asyncio.create_task(copy(sr, cw, 'server')),
                 asyncio.create_task(watchdog())]
        done, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        for t in pending:
            t.cancel()
        await asyncio.gather(*pending, return_exceptions=True)
        t = done.pop()
        try:
            return t.result(), None
        except Exception as e:
            side = 'client' if t is tasks[0] else 'server'
            return f'{side} error', e

    async def session(self, cr, cw):
        sid = self.next_id
        self.next_id += 1
        peer = cw.get_extra_info('peername')
        who = f'#{sid} {peer[0]}:{peer[1]}' if peer else f'#{sid}'
        t0 = time.monotonic()
        target = '-'
        if self.sessions >= self.args.max_sessions:
            cw.write(b'ERR BUSY all sessions in use\r\n')
            await cw.drain()
            cw.close()
            log(f'{who} ERR BUSY')
            return
        self.sessions += 1
        sw = None
        try:
            host, port = await self.read_request(cr)
            target = f'{host}:{port}'
            if self.args.refuse:
                raise Refused(self.args.refuse, 'forced by --refuse')
            try:
                sr, sw = await asyncio.wait_for(self.connect(host, port), TOTAL_WAIT)
            except asyncio.TimeoutError:
                raise Refused('TIMEOUT', f'no TLS connection to {host}:{port} in {TOTAL_WAIT} s')
            ok_ms = (time.monotonic() - t0) * 1000
            cw.write(b'OK\r\n')
            await cw.drain()
            tls = sw.get_extra_info('ssl_object')
            log(f'{who} {target} OK in {ok_ms:.0f} ms, {tls.version()} {tls.cipher()[0]}')
            if self.args.reset:
                rst(cw)
                sw.close()
                log(f'{who} {target} reset (forced by --reset)')
                return
            stats = {'client': 0, 'server': 0}
            how, exc = await self.pump(cr, cw, sr, sw, stats)
            if how == 'server error':
                rst(cw)
            else:
                cw.close()
            sw.close()
            secs = time.monotonic() - t0
            extra = f' ({exc!r})' if exc else ''
            log(f'{who} {target} ended: {how}{extra}, {stats["client"]} bytes up, '
                f'{stats["server"]} down, {secs:.1f} s')
        except Refused as e:
            try:
                cw.write(f'ERR {e.code} {e.text}\r\n'.encode('ascii', 'replace'))
                await cw.drain()
            except OSError:
                pass
            cw.close()
            log(f'{who} {target} ERR {e.code} {e.text}')
        except Exception as e:
            log(f'{who} {target} failed: {e!r}')
            rst(cw)
            if sw is not None:
                sw.close()
        finally:
            self.sessions -= 1


# OpenSSL's SSL_OP_ALLOW_NO_DHE_KEX, which Python doesn't name: allows psk_ke.
OP_ALLOW_NO_DHE_KEX = 0x400


def pairing_key(text):
    """26 base32 characters to the 16-byte PSK; case, spaces and '-' ignored."""
    t = text.upper().replace(' ', '').replace('-', '')
    if len(t) != 26:
        raise ValueError('a pairing key is 26 characters')
    alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567'
    if t[-1] not in alphabet or alphabet.index(t[-1]) & 3:
        raise ValueError('pairing key has bits past 128')
    key = base64.b32decode(t + '======')
    if len(key) != 16:
        raise ValueError('pairing key has bits past 128')
    return key


def psk_context(pairs):
    """Server context for the PSK listener: TLS 1.3 only, keys by identity."""
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.options |= OP_ALLOW_NO_DHE_KEX
    ctx.num_tickets = 2

    def lookup(identity):
        key = pairs.get(identity)
        if key is None:
            log(f'unknown device {identity!r}')
            return b''
        return key
    ctx.set_psk_server_callback(lookup)
    return ctx


async def front(args):
    """--front: TLS in front of a plain server."""
    host, _, port = args.front.rpartition(':')
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(args.cert, args.key)
    helper = Helper(args)
    count = [0]

    async def session(cr, cw):
        count[0] += 1
        who = f'#{count[0]}'
        tls = cw.get_extra_info('ssl_object')
        try:
            sr, sw = await asyncio.open_connection(host, int(port))
        except OSError as e:
            log(f'{who} front: no connection to {args.front}: {e}')
            cw.close()
            return
        log(f'{who} front: {tls.version()} {tls.cipher()[0]}, resumed {tls.session_reused}')
        stats = {'client': 0, 'server': 0}
        how, exc = await helper.pump(cr, cw, sr, sw, stats)
        cw.close()
        sw.close()
        log(f'{who} front ended: {how}, {stats["client"]} bytes up, {stats["server"]} down')

    server = await asyncio.start_server(session, args.listen, args.port, ssl=ctx)
    addr = server.sockets[0].getsockname()
    log(f'listening on {addr[0]}:{addr[1]}')
    await server.serve_forever()


async def main():
    ap = argparse.ArgumentParser(description='Stand-in for Pollen\'s TLS helper.')
    ap.add_argument('--listen', default='127.0.0.1', help='address to listen on (default 127.0.0.1)')
    ap.add_argument('--port', type=int, default=4443, help='port, 0 for any free one (default 4443)')
    ap.add_argument('--refuse', choices=CODES, help='answer every request with this ERR code')
    ap.add_argument('--reset', action='store_true', help='reset each connection right after OK')
    ap.add_argument('--max-sessions', type=int, default=3)
    ap.add_argument('--idle', type=float, default=1800, help='idle timeout in seconds (default 1800)')
    ap.add_argument('--pair', action='append', default=[], metavar='ID:KEY',
                    help='a paired device for the PSK listener')
    ap.add_argument('--psk-port', type=int, default=4444,
                    help='PSK listener port, 0 for any free one (default 4444)')
    ap.add_argument('--front', metavar='HOST:PORT', help='TLS in front of this plain server')
    ap.add_argument('--cert', help='--front: the server certificate chain (PEM)')
    ap.add_argument('--key', help='--front: its key (PEM)')
    args = ap.parse_args()
    if args.front:
        if not args.cert or not args.key:
            ap.error('--front needs --cert and --key')
        await front(args)
        return
    pairs = {}
    for p in args.pair:
        ident, _, key = p.partition(':')
        try:
            pairs[ident] = pairing_key(key)
        except ValueError as e:
            ap.error(f'--pair {ident}: {e}')
    helper = Helper(args)
    server = await asyncio.start_server(helper.session, args.listen, args.port,
                                        limit=LINE_MAX)
    addr = server.sockets[0].getsockname()
    log(f'listening on {addr[0]}:{addr[1]}')
    servers = [server]
    if pairs:
        psk = await asyncio.start_server(helper.session, args.listen, args.psk_port,
                                         limit=LINE_MAX, ssl=psk_context(pairs))
        addr = psk.sockets[0].getsockname()
        log(f'PSK listening on {addr[0]}:{addr[1]} for {", ".join(sorted(pairs))}')
        servers.append(psk)
    await asyncio.gather(*(s.serve_forever() for s in servers))


if __name__ == '__main__':
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        sys.exit(0)
