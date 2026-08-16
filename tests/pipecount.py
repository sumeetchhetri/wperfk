# usage: pipecount.py PORT: print how many requests arrive in the first read of the
# first connection that sends anything, then exit (wperfk's startup probe sends nothing).
import socket, sys, time
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', int(sys.argv[1]))); s.listen(64); s.settimeout(10)
while True:
    c, _ = s.accept()
    c.settimeout(2)
    try:
        time.sleep(0.2)        # let a whole batch arrive
        data = c.recv(65536)
    except OSError:
        data = b''
    if data:
        print(data.count(b' HTTP/1.1\r\n')); sys.stdout.flush()
        break
    c.close()
