#!/usr/bin/env python3
"""Host test for aapnetd (v4.6-net): the real server code (src/aapnetd/aapnetd.c built with
-DAAPNET_HOST, network bring-up compiled out) against the real client (tools/aapnet.py) and raw
sockets. usage: aapnetd_host_test.py <aapnetd-host binary> <repo root>"""
import hashlib
import hmac
import importlib.util
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

BIN, ROOT = sys.argv[1], sys.argv[2]
spec = importlib.util.spec_from_file_location('aapnet', os.path.join(ROOT, 'tools', 'aapnet.py'))
aapnet = importlib.util.module_from_spec(spec)
spec.loader.exec_module(aapnet)

T = tempfile.mkdtemp(prefix='aapnetd-test-')
BASE = os.path.join(T, 'aap')
OUTSIDE = os.path.join(T, 'outside')
os.makedirs(os.path.join(BASE, 'logs'))
os.makedirs(OUTSIDE)
KEY = b'0123456789abcdef0123456789ABCDEF'
with open(os.path.join(BASE, 'net.key'), 'wb') as f:
    f.write(KEY + b'\n')
with open(os.path.join(BASE, 'logs.on'), 'w') as f:
    f.write('on\n')
with open(os.path.join(BASE, 'logs', 'plugin.log'), 'w') as f:
    f.write('plugin line\n' * 100)
with open(os.path.join(BASE, 'cicaalive'), 'wb') as f:
    f.write(b'\x7fELF old')
with open(os.path.join(OUTSIDE, 'secret'), 'w') as f:
    f.write('secret\n')
os.symlink(OUTSIDE, os.path.join(BASE, 'evil'))                 # dir symlink escaping the base
os.symlink(os.path.join(OUTSIDE, 'secret'), os.path.join(BASE, 'lnk'))   # file symlink
s = socket.socket(); s.bind(('127.0.0.1', 0)); PORT = s.getsockname()[1]; s.close()
STOP = os.path.join(T, 'aap.stop')
srv = subprocess.Popen([BIN, 'fg', '--base', BASE, '--key', os.path.join(BASE, 'net.key'), '--addr', '127.0.0.1',
                        '--port', str(PORT), '--stop', STOP, '--logon', os.path.join(BASE, 'logs.on'),
                        '--logfile', os.path.join(BASE, 'logs', 'aapnetd.log'), '--logdir', os.path.join(BASE, 'logs')],
                       stderr=open(os.path.join(T, 'server.err'), 'w'))
fails = 0


def check(cond, what):
    global fails
    print(('ok   ' if cond else 'FAIL ') + what)
    if not cond:
        fails += 1


def conn():
    for _ in range(50):
        try:
            return aapnet.Conn('127.0.0.1', PORT, KEY, 20)
        except aapnet.AapnetError as e:
            if 'cannot connect' not in str(e):
                raise
            time.sleep(0.1)
    raise SystemExit('server did not come up')


def raw():
    r = socket.create_connection(('127.0.0.1', PORT), timeout=20)
    f = r.makefile('rb')
    return r, f, f.readline().decode().split()


def cli(*args):
    p = subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'aapnet.py'), '--host', '127.0.0.1',
                        '--port', str(PORT), '--key', os.path.join(BASE, 'net.key')] + list(args),
                       capture_output=True, text=True, timeout=120, cwd=T)
    return p.returncode, p.stdout + p.stderr


try:
    c = conn()
    c.close()
    # ---------------- authentication
    r, f, b = raw()
    check(b[0] == 'AAPNET1' and len(b[2]) == 32, 'banner AAPNET1 <ver> <32-hex nonce>: %s' % b)
    r.sendall(b'AUTH ' + hmac.new(b'f' * 32, ('AAPNET1 ' + b[2]).encode(), hashlib.sha256).hexdigest().encode() + b'\n')
    check(f.readline().strip() == b'ERR auth', 'wrong key -> ERR auth')
    check(f.readline() == b'', 'wrong key -> connection closed')
    r.close()
    r, f, b = raw()
    r.sendall(b'STAT\n')
    check(f.readline().strip() == b'ERR auth', 'command before AUTH refused')
    r.close()
    r, f, b = raw()
    r.sendall(b'AUTH ' + hmac.new(KEY, ('AAPNET1 ' + 'x' * 32).encode(), hashlib.sha256).hexdigest().encode() + b'\n')
    check(f.readline().strip() == b'ERR auth', 'replayed MAC for another nonce refused')
    r.close()
    r1, f1, b1 = raw(); r1.close()
    r2, f2, b2 = raw(); r2.close()
    check(b1[2] != b2[2], 'nonce differs per connection')

    c = conn()
    st = c.cmd_blob('STAT').decode()
    check('version 4.6-e61-net1' in st and 'uptime_s' in st and 'listen 127.0.0.1' in st, 'STAT')
    # ---------------- PUT/GET round trips, hash edge lengths
    for n in (0, 1, 55, 56, 63, 64, 65, 4095, 4096, 4097, 1 << 20):
        data = os.urandom(n)
        c.put(data, 'rt.bin')
        got = c.get('rt.bin')
        ok = got == data and open(os.path.join(BASE, 'rt.bin'), 'rb').read() == data
        if not ok or n in (0, 1 << 20):
            check(ok, 'PUT/GET round trip %d bytes (server sha256 == hashlib)' % n)
    big = os.urandom(8 << 20)
    c.put(big, 'big.bin')
    check(c.get('big.bin') == big, 'PUT/GET exactly 8 MB')
    c.send('PUT toobig.bin %d %s' % ((8 << 20) + 1, '0' * 64))
    check(c.line().startswith('ERR size'), 'PUT 8 MB + 1 refused before any data')
    check(not os.path.exists(os.path.join(BASE, 'toobig.bin')), '... and nothing written')
    # hash mismatch
    c.send('PUT cicaalive 5 %s' % hashlib.sha256(b'xxxxx').hexdigest())
    check(c.line() == 'GO', 'PUT GO')
    c.s.sendall(b'yyyyy')
    check(c.line().startswith('ERR hash-mismatch'), 'PUT with wrong hash -> ERR hash-mismatch')
    check(open(os.path.join(BASE, 'cicaalive'), 'rb').read() == b'\x7fELF old', '... target unchanged')
    check(not [n for n in os.listdir(BASE) if n.endswith('.aapnet-tmp')], '... no temp file left')
    c.put(b'new', 'cicaalive')
    check(os.stat(os.path.join(BASE, 'cicaalive')).st_mode & 0o777 == 0o755, 'PUT cicaalive -> mode 755')
    c.put(b'k', 'hu.key')
    check(os.stat(os.path.join(BASE, 'hu.key')).st_mode & 0o777 == 0o600, 'PUT hu.key -> mode 600')
    # absolute path under the base, sub directories created
    c.put(b'abs', BASE + '/staged/deep/a.txt')
    check(open(os.path.join(BASE, 'staged', 'deep', 'a.txt'), 'rb').read() == b'abs', 'absolute path under the base + mkdir')
    # ---------------- path confinement
    bad = ['../x', '/etc/passwd', BASE + '/../outside/secret', BASE + 'x/y', 'a//b', '.hidden', 'logs/.x',
           'evil/secret', 'evil/new', 'lnk', 'x/', '/', '', 'a;b', 'a\\b', 'a%2e', 'a/b/c/d/e/f/g',
           'x' * 201, 'staged/../../outside/secret', './cicaalive', 'staged/./a']
    for p in bad:
        c.send('GET ' + p)
        r = c.line()
        okg = r.startswith('ERR')
        c.send('PUT %s 1 %s' % (p, hashlib.sha256(b'z').hexdigest()))
        r2 = c.line()
        okp = r2.startswith('ERR')
        check(okg and okp, 'path %-40r refused (GET: %s | PUT: %s)' % (p[:40], r, r2))
    check(open(os.path.join(OUTSIDE, 'secret')).read() == 'secret\n' and os.listdir(OUTSIDE) == ['secret'],
          'nothing outside the base touched')
    c.send('PUT net.key 1 %s' % hashlib.sha256(b'z').hexdigest())
    check(c.line().startswith('ERR protected'), 'PUT net.key refused')
    c.send('GET logs')
    check(c.line().startswith('ERR is-dir'), 'GET of a directory refused')
    c.send('GET nosuch')
    check(c.line().startswith('ERR open'), 'GET missing file -> ERR open')
    # ---------------- LIST
    lst = aapnet.parse_list(c.cmd_blob('LIST').decode())
    names = {p: t for t, _, _, p in lst}
    check(names.get('cicaalive') == 'f' and names.get('logs/') == 'd' and names.get('logs/plugin.log') == 'f', 'LIST files + dirs')
    check(names.get('evil') == 'l' and names.get('lnk') == 'l' and not any(p.startswith('evil/') for p in names), 'LIST shows symlinks, never follows them')
    sizes = {p: s for t, s, _, p in lst}
    check(sizes.get('big.bin') == 8 << 20, 'LIST sizes')
    c.send('LIST evil')
    check(c.line().startswith('ERR'), 'LIST through a symlink refused')
    # ---------------- RESTART-PLAYER
    c.send('RESTART-PLAYER')
    check(c.line().startswith('OK') and os.path.exists(STOP), 'RESTART-PLAYER creates the stop file')
    # ---------------- unknown / long line
    c.send('SHELL ls')
    check(c.line().startswith('ERR unknown'), 'unknown command refused')
    c.send('RUN /bin/sh')
    check(c.line().startswith('ERR unknown'), 'no generic command execution')
    c.close()
    r, f, b = raw()
    r.sendall(b'AUTH ' + hmac.new(KEY, ('AAPNET1 ' + b[2]).encode(), hashlib.sha256).hexdigest().encode() + b'\n')
    f.readline()
    r.sendall(b'STAT ' + b'A' * 5000 + b'\n')
    check(f.readline() == b'', 'over-long command line -> connection closed')
    r.close()
    # ---------------- RUN-STAGED
    c = conn()
    c.send('RUN-STAGED')
    check(c.line().startswith('ERR no staged'), 'RUN-STAGED without staged/update.sh refused')
    c.close()
    upd = os.path.join(T, 'upd')
    os.makedirs(upd)
    with open(os.path.join(upd, 'update.sh'), 'w') as f:
        f.write('#!/bin/sh\necho "staged dir $1"\nls "$1"\necho "RESULT CHANGED=1 REBOOT_NEEDED=1"\nexit 3\n')
    with open(os.path.join(upd, 'cicaalive'), 'wb') as f:
        f.write(b'payload')
    with open(os.path.join(upd, '.SHA256SUMS.TXT'), 'w') as f:
        f.write('x')
    rc, out = cli('run-staged', upd)
    check(rc == 1 and 'staged dir ' + BASE + '/staged' in out and 'exit code 3' in out and 'cicaalive' in out,
          'aapnet.py run-staged <dir>: files uploaded, script run, output + exit code back')
    check(open(os.path.join(BASE, 'staged', 'cicaalive'), 'rb').read() == b'payload'
          and not os.path.exists(os.path.join(BASE, 'staged', '.SHA256SUMS.TXT')), '... dot files not uploaded')
    check('reboot needed' in out and not os.path.exists(os.path.join(BASE, 'REBOOT.host')), '... no reboot without --reboot')
    with open(os.path.join(upd, 'update.sh'), 'w') as f:
        f.write('#!/bin/sh\necho start\nsleep 100\necho never\n')
    t0 = time.time()
    rc, out = cli('--timeout', '5', 'run-staged', os.path.join(upd, 'update.sh'))
    check(rc == 1 and 'start' in out and 'never' not in out and 'exit code -2' in out and time.time() - t0 < 30,
          'RUN-STAGED timeout kills the script (%.1f s)' % (time.time() - t0))
    with open(os.path.join(upd, 'update.sh'), 'w') as f:
        f.write('#!/bin/sh\necho "RESULT CHANGED=1 REBOOT_NEEDED=1"\nexit 0\n')
    rc, out = cli('run-staged', os.path.join(upd, 'update.sh'), '--reboot')
    check(rc == 0 and os.path.exists(os.path.join(BASE, 'REBOOT.host')), 'run-staged --reboot -> REBOOT (host marker)')
    # ---------------- client commands
    rc, out = cli('stat')
    check(rc == 0 and 'version' in out, 'aapnet.py stat')
    rc, out = cli('ls')
    check(rc == 0 and 'logs/plugin.log' in out, 'aapnet.py ls')
    rc, out = cli('logs', os.path.join(T, 'gotlogs'))
    check(rc == 0 and open(os.path.join(T, 'gotlogs', 'logs', 'plugin.log')).read() == 'plugin line\n' * 100
          and os.path.exists(os.path.join(T, 'gotlogs', 'logs', 'aapnetd.log')), 'aapnet.py logs (incl. aapnetd.log, logs.on respected)')
    with open(os.path.join(T, 'up.bin'), 'wb') as f:
        f.write(b'U' * 1000)
    rc, out = cli('put', os.path.join(T, 'up.bin'), 'aapnetd')
    check(rc == 2 and '--force' in out, 'aapnet.py put aapnetd needs --force')
    rc, out = cli('put', os.path.join(T, 'up.bin'), 'x/up.bin')
    rc2, out2 = cli('get', 'x/up.bin', os.path.join(T, 'down.bin'))
    check(rc == 0 and rc2 == 0 and open(os.path.join(T, 'down.bin'), 'rb').read() == b'U' * 1000, 'aapnet.py put + get')
    rc, out = cli('log')
    check(rc == 0 and 'PUT x/up.bin' in out, 'aapnet.py log (RAM ring)')
    os.unlink(os.path.join(BASE, 'logs.on'))
    before = os.path.getsize(os.path.join(BASE, 'logs', 'aapnetd.log'))
    cli('stat')
    check(os.path.getsize(os.path.join(BASE, 'logs', 'aapnetd.log')) == before, 'no HDD log lines without logs.on')
    rc, out = subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'aapnet.py'), '--host', '127.0.0.1',
                              '--port', str(PORT), '--key', os.path.join(T, 'up.bin'), 'stat'],
                             capture_output=True, text=True).returncode, ''
    check(rc == 2, 'aapnet.py refuses a key file that is not hex')
    check(srv.poll() is None, 'server still running after all tests')
finally:
    srv.kill()
    srv.wait()
    shutil.rmtree(T, ignore_errors=True)
print('AAPNETD HOST TEST: %s' % ('OK' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)
