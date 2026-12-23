#!/usr/bin/env python3
"""aapnet.py - client for aapnetd (v4.6-net) on the E61 CIC over the USB-Ethernet cable.
Python 3.6+, standard library only (Windows or Linux laptop).

  aapnet.py [--host 192.168.77.1] [--port 7700] [--key net.key] <command> ...

  stat                              version, uptime, interface, uid, ...
  log                               aapnetd's own recent log lines (RAM)
  ls [dir]                          files under /mnt/hbdebug/aap (or a sub directory)
  get <remote> [local]              download one file (sha256 checked)
  put <local> <remote> [--force]    upload one file (temp file + sha256 check + rename on the CIC)
  logs <outdir>                     download every file under logs/
  restart-player                    ask cicaalive to stop; the plugin starts the display again
  run-staged <update.sh|dir> [files...] [--timeout S] [--reboot]
                                    upload files + update.sh to staged/, run it, print its output
                                    (a dir = the output of tools/mk_update.sh)
  reboot                            clean CIC reboot (dspload sysreboot)

The key file holds the same 32 hex characters as /mnt/hbdebug/aap/net.key (stick: AANET.KEY).
Default search: --key, $AAPNET_KEY_FILE, net.key next to this script, ../out/net.key, ./net.key.
Paths on the CIC are relative to /mnt/hbdebug/aap (absolute paths under it are accepted too).
"""
import argparse
import hashlib
import hmac
import os
import socket
import sys
import time

PROTECTED = {'aapnetd', 'net.key', 'devn-asix-r1.so'}   # need --force (net.key is refused by the CIC anyway)


class AapnetError(Exception):
    pass


def find_key(arg):
    here = os.path.dirname(os.path.abspath(__file__))
    cands = [arg] if arg else []
    if os.environ.get('AAPNET_KEY_FILE'):
        cands.append(os.environ['AAPNET_KEY_FILE'])
    cands += [os.path.join(here, 'net.key'), os.path.join(here, '..', 'out', 'net.key'), 'net.key']
    for c in cands:
        if c and os.path.isfile(c):
            with open(c, 'rb') as f:
                raw = f.read().split()
            k = raw[0] if raw else b''
            if len(k) >= 32 and all(ch in b'0123456789abcdefABCDEF' for ch in k):
                return k[:128]
            raise AapnetError('bad key file %s (need 32+ hex characters)' % c)
    raise AapnetError('no key file (use --key, see --help)')


class Conn:
    def __init__(self, host, port, key, timeout=30.0):
        self.timeout = timeout
        try:
            self.s = socket.create_connection((host, port), timeout=timeout)
        except OSError as e:
            raise AapnetError('cannot connect to %s:%d (%s). Cable in, laptop IP 192.168.77.2/24?' % (host, port, e))
        self.s.settimeout(timeout)
        self.f = self.s.makefile('rb')
        banner = self.line()
        parts = banner.split()
        if len(parts) != 3 or parts[0] != 'AAPNET1':
            raise AapnetError('unexpected banner %r' % banner)
        self.version, nonce = parts[1], parts[2]
        mac = hmac.new(key, ('AAPNET1 ' + nonce).encode(), hashlib.sha256).hexdigest()
        self.send('AUTH ' + mac)
        r = self.line()
        if r != 'OK':
            raise AapnetError('authentication refused (%s): wrong net.key?' % r)

    def send(self, line):
        self.s.sendall(line.encode() + b'\n')

    def line(self):
        b = self.f.readline(4096)
        if not b:
            raise AapnetError('connection closed by the CIC')
        return b.decode('utf-8', 'replace').rstrip('\r\n')

    def read(self, n):
        out = bytearray()
        while len(out) < n:
            b = self.f.read(n - len(out))
            if not b:
                raise AapnetError('connection closed after %d of %d bytes' % (len(out), n))
            out += b
        return bytes(out)

    def expect_ok(self, r):
        if not r.startswith('OK'):
            raise AapnetError(r)
        return r

    def blob(self):
        r = self.expect_ok(self.line())
        return self.read(int(r.split()[1]))

    def cmd_blob(self, line):
        self.send(line)
        return self.blob()

    def get(self, remote):
        self.send('GET ' + remote)
        r = self.expect_ok(self.line())
        n = int(r.split()[1])
        data = self.read(n)
        t = self.line()
        if not t.startswith('SHA ') or t[4:].lower() != hashlib.sha256(data).hexdigest():
            raise AapnetError('GET %s: hash check failed (%s)' % (remote, t))
        return data

    def put(self, data, remote):
        h = hashlib.sha256(data).hexdigest()
        self.send('PUT %s %d %s' % (remote, len(data), h))
        r = self.line()
        if r != 'GO':
            raise AapnetError('PUT %s: %s' % (remote, r))
        self.s.sendall(data)
        r = self.expect_ok(self.line())
        if r.split()[1].lower() != h:
            raise AapnetError('PUT %s: CIC reports a different hash: %s' % (remote, r))
        return h

    def close(self):
        try:
            self.send('QUIT')
            self.line()
        except Exception:
            pass
        try:
            self.s.close()
        except OSError:
            pass


def parse_list(text):
    """lines 'f <size> <mtime> <path>' / 'd 0 0 <path>/' / 'l 0 0 <path>'"""
    out = []
    for ln in text.splitlines():
        p = ln.split(' ', 3)
        if len(p) == 4 and p[0] in 'fdl?':
            out.append((p[0], int(p[1]) if p[1].lstrip('-').isdigit() else -1, int(p[2]) if p[2].isdigit() else 0, p[3]))
    return out


def safe_local(outdir, rel):
    rel = rel.replace('\\', '/')
    parts = [p for p in rel.split('/') if p]
    if not parts or any(p in ('.', '..') for p in parts):
        raise AapnetError('refusing local path %r' % rel)
    return os.path.join(outdir, *parts)


def staged_files(args):
    """run-staged <update.sh|dir> [files...] -> [(local path, staged name)]"""
    first = args[0]
    if os.path.isdir(first):
        script = os.path.join(first, 'update.sh')
        files = [os.path.join(first, n) for n in sorted(os.listdir(first))
                 if n not in ('update.sh', 'update.log') and not n.startswith('.')
                 and os.path.isfile(os.path.join(first, n))] + list(args[1:])
    else:
        script, files = first, list(args[1:])
    if not os.path.isfile(script):
        raise AapnetError('no update script %s' % script)
    out = []
    for f in files:
        n = os.path.basename(f)
        if n in ('update.sh', 'update.log') or n.startswith('.'):
            raise AapnetError('file name %s not allowed in staged/' % n)
        out.append((f, n))
    out.append((script, 'update.sh'))   # last: the script only appears once every file is there
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--host', default=os.environ.get('AAPNET_HOST', '192.168.77.1'))
    ap.add_argument('--port', type=int, default=int(os.environ.get('AAPNET_PORT', '7700')))
    ap.add_argument('--key')
    ap.add_argument('--timeout', type=float, default=None, help='run-staged: seconds the script may run (default 600)')
    ap.add_argument('--force', action='store_true')
    ap.add_argument('--reboot', action='store_true', help='run-staged: reboot the CIC if the script says REBOOT_NEEDED=1')
    ap.add_argument('cmd')
    ap.add_argument('args', nargs='*')
    a = ap.parse_args(argv)
    key = find_key(a.key)
    io_timeout = 60.0
    if a.cmd == 'run-staged':
        io_timeout = (a.timeout or 600) + 90
    c = Conn(a.host, a.port, key, io_timeout)
    rc = 0
    try:
        if a.cmd == 'stat':
            sys.stdout.write(c.cmd_blob('STAT').decode('utf-8', 'replace'))
        elif a.cmd == 'log':
            sys.stdout.write(c.cmd_blob('LOG').decode('utf-8', 'replace'))
        elif a.cmd == 'ls':
            text = c.cmd_blob('LIST' + (' ' + a.args[0] if a.args else '')).decode('utf-8', 'replace')
            for t, size, mt, p in parse_list(text):
                when = time.strftime('%Y-%m-%d %H:%M', time.localtime(mt)) if mt > 0 else '-'
                print('%s %10s  %s  %s' % (t, size if t == 'f' else '', when, p))
        elif a.cmd == 'get':
            if not a.args:
                raise AapnetError('get <remote> [local]')
            data = c.get(a.args[0])
            out = a.args[1] if len(a.args) > 1 else os.path.basename(a.args[0].rstrip('/'))
            with open(out, 'wb') as f:
                f.write(data)
            print('%s -> %s (%d bytes, sha256 ok)' % (a.args[0], out, len(data)))
        elif a.cmd == 'put':
            if len(a.args) != 2:
                raise AapnetError('put <local> <remote>')
            if os.path.basename(a.args[1]) in PROTECTED and not a.force:
                raise AapnetError('%s: a broken copy can cut the link until the next stick; add --force' % a.args[1])
            with open(a.args[0], 'rb') as f:
                data = f.read()
            h = c.put(data, a.args[1])
            print('%s -> %s (%d bytes, sha256 %s...)' % (a.args[0], a.args[1], len(data), h[:16]))
        elif a.cmd == 'logs':
            if len(a.args) != 1:
                raise AapnetError('logs <outdir>')
            os.makedirs(a.args[0], exist_ok=True)
            text = c.cmd_blob('LIST logs').decode('utf-8', 'replace')
            n = 0
            for t, size, mt, p in parse_list(text):
                if t != 'f':
                    continue
                data = c.get(p)
                dst = safe_local(a.args[0], p)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst, 'wb') as f:
                    f.write(data)
                print('%s (%d bytes)' % (p, len(data)))
                n += 1
            print('%d files -> %s' % (n, a.args[0]))
        elif a.cmd == 'restart-player':
            c.send('RESTART-PLAYER')
            print(c.expect_ok(c.line()))
        elif a.cmd == 'run-staged':
            if not a.args:
                raise AapnetError('run-staged <update.sh|dir> [files...]')
            for local, name in staged_files(a.args):
                with open(local, 'rb') as f:
                    data = f.read()
                c.put(data, 'staged/' + name)
                print('staged/%s (%d bytes)' % (name, len(data)))
            c.send('RUN-STAGED' + (' %d' % int(a.timeout) if a.timeout else ''))
            r = c.line()
            if not r.startswith('RC '):
                raise AapnetError(r)
            code = int(r.split()[1])
            out = c.blob().decode('utf-8', 'replace')
            sys.stdout.write(out)
            print('== update.sh exit code %d' % code)
            rc = 0 if code == 0 else 1
            if code == 0 and 'REBOOT_NEEDED=1' in out and a.reboot:
                c.send('REBOOT YES')
                print(c.expect_ok(c.line()))
            elif 'REBOOT_NEEDED=1' in out:
                print('reboot needed: aapnet.py reboot')
        elif a.cmd == 'reboot':
            c.send('REBOOT YES')
            print(c.expect_ok(c.line()))
        else:
            raise AapnetError('unknown command %s (see --help)' % a.cmd)
    finally:
        c.close()
    return rc


if __name__ == '__main__':
    try:
        sys.exit(main())
    except AapnetError as e:
        print('ERROR: %s' % e, file=sys.stderr)
        sys.exit(2)
