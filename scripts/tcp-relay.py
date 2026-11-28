#!/usr/bin/env python3
"""Pair two CommLink clients by invite, then forward their TCP bytes."""

import argparse
import asyncio
import ipaddress
import re
import secrets
import ssl

INVITE_LIFETIME = 300
HANDSHAKE_TIMEOUT = 10
CLOSE_TIMEOUT = 1
MAX_CONNECTIONS = 128
MAX_LINE = 128
CREATE = b"COMMLINK/1 CREATE\n"
JOIN = re.compile(rb"COMMLINK/1 JOIN ([A-Za-z0-9_-]{24})\n")


async def send(writer, data):
    writer.write(data)
    await writer.drain()


async def pipe(reader, writer):
    while True:
        data = await reader.read(64 * 1024)
        if not data:
            return
        await send(writer, data)


async def bridge(host_reader, host_writer, guest_reader, guest_writer):
    await send(host_writer, b"READY\n")
    await send(guest_writer, b"READY\n")
    tasks = [
        asyncio.create_task(pipe(host_reader, guest_writer)),
        asyncio.create_task(pipe(guest_reader, host_writer)),
    ]
    try:
        await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
    finally:
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)


class Relay:
    def __init__(self):
        self.invites = {}
        self.connections = 0

    async def handle(self, reader, writer):
        self.connections += 1
        try:
            if self.connections > MAX_CONNECTIONS:
                await send(writer, b"ERROR Relay is busy\n")
                return
            line = await asyncio.wait_for(reader.readline(), HANDSHAKE_TIMEOUT)
            if line == CREATE:
                await self.create(reader, writer)
            elif match := JOIN.fullmatch(line):
                await self.join(match[1], reader, writer)
            elif line:
                await send(writer, b"ERROR Invalid invite request\n")
        except (ConnectionError, OSError, asyncio.TimeoutError, ValueError):
            pass
        finally:
            self.connections -= 1
            writer.close()
            # Bound TLS shutdown when a peer keeps the connection half-open.
            try:
                await asyncio.wait_for(writer.wait_closed(), CLOSE_TIMEOUT)
            except (ConnectionError, OSError, asyncio.TimeoutError):
                writer.transport.abort()

    async def create(self, reader, writer):
        code = secrets.token_urlsafe(18).encode("ascii")
        while code in self.invites:
            code = secrets.token_urlsafe(18).encode("ascii")
        loop = asyncio.get_running_loop()
        match = loop.create_future()
        finished = loop.create_future()
        self.invites[code] = (match, finished)
        # While waiting, the host must send no payload. Reading one byte also
        # releases the invite promptly if the host disconnects.
        early_data = asyncio.create_task(reader.read(1))
        try:
            await send(writer, b"INVITE " + code + b"\n")
            done, _ = await asyncio.wait(
                (match, early_data), timeout=INVITE_LIFETIME, return_when=asyncio.FIRST_COMPLETED
            )
            if early_data in done:
                if early_data.result():
                    await send(writer, b"ERROR Wait for the invite to be joined\n")
                return
            if match not in done:
                await send(writer, b"ERROR Invite expired\n")
                return
            early_data.cancel()
            await asyncio.gather(early_data, return_exceptions=True)
            guest_reader, guest_writer = match.result()
            await bridge(reader, writer, guest_reader, guest_writer)
        finally:
            if self.invites.get(code) == (match, finished):
                self.invites.pop(code)
            early_data.cancel()
            await asyncio.gather(early_data, return_exceptions=True)
            finished.set_result(None)

    async def join(self, code, reader, writer):
        invite = self.invites.pop(code, None)
        if invite is None:
            await send(writer, b"ERROR Invite is invalid, expired, or already used\n")
            return
        match, finished = invite
        match.set_result((reader, writer))
        await asyncio.shield(finished)


async def run(host, port, context):
    relay = Relay()
    server = await asyncio.start_server(
        relay.handle, host, port, limit=MAX_LINE, ssl=context,
        ssl_handshake_timeout=HANDSHAKE_TIMEOUT if context else None,
    )
    async with server:
        for listener in server.sockets:
            address, bound_port = listener.getsockname()[:2]
            if ":" in address:
                address = f"[{address}]"
            scheme = "tls" if context else "tcp"
            print(f"Listening on {scheme}://{address}:{bound_port}", flush=True)
        await server.serve_forever()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1", help="address to listen on")
    parser.add_argument("--port", type=int, default=8765, help="TCP port to listen on")
    parser.add_argument("--cert", help="TLS certificate chain in PEM format")
    parser.add_argument("--key", help="TLS private key in PEM format")
    args = parser.parse_args()
    if bool(args.cert) != bool(args.key):
        parser.error("--cert and --key must be supplied together")
    if not 0 <= args.port <= 65535:
        parser.error("--port must be between 0 and 65535")

    context = None
    if args.cert:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        try:
            context.load_cert_chain(args.cert, args.key)
        except OSError as error:
            parser.error(str(error))
    else:
        try:
            loopback = ipaddress.ip_address(args.host).is_loopback
        except ValueError:
            loopback = False
        if not loopback:
            parser.error("use TLS when listening outside loopback")

    try:
        asyncio.run(run(args.host, args.port, context))
    except KeyboardInterrupt:
        pass
    except OSError as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
