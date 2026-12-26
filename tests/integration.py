"""Starts the real server and talks to it over TCP."""
import socket, subprocess, sys, time

PORT = 6399
binary = sys.argv[1] if len(sys.argv) > 1 else "./server"

def start(*extra):
    p = subprocess.Popen([binary, "--port", str(PORT), *extra], stdout=subprocess.PIPE, text=True)
    assert "listening" in p.stdout.readline()
    return p

def connect():
    s = socket.create_connection(("127.0.0.1", PORT), timeout=10)
    return s, s.makefile("r")

def ask(conn, line):
    conn[0].sendall((line + "\n").encode())
    return conn[1].readline().strip()

def stop(p):
    p.terminate()
    assert p.wait(timeout=10) == 0

server = start("--rate", "0")
try:
    a, b = connect(), connect()
    assert ask(a, "PING") == "PONG"
    assert ask(a, "SET name Itisha M") == "OK"
    assert ask(b, "GET name") == "VALUE Itisha M"
    assert ask(a, "SETEX temp 1 v") == "OK"
    time.sleep(1.2)
    assert ask(a, "GET temp") == "NOT_FOUND"
    assert ask(a, "DEL name") == "OK"
    a[0].sendall(b"PI"); time.sleep(0.1); a[0].sendall(b"NG\nPING\n")  # split and batched input
    assert a[1].readline() == "PONG\n" and a[1].readline() == "PONG\n"
    big = connect()
    big[0].sendall(b"x" * 5000 + b"\n")
    assert big[1].readline().startswith("ERR line too long")
    c = connect()
    c[0].sendall(b"PING\n" * 20000)  # large pipeline
    assert all(c[1].readline() == "PONG\n" for _ in range(20000))
finally:
    stop(server)

server = start("--rate", "1", "--burst", "2")
try:
    a = connect()
    assert [ask(a, "PING") for _ in range(3)] == ["PONG", "PONG", "ERR rate_limited"]
finally:
    stop(server)

server = start("--idle-timeout", "1")
try:
    a = connect()
    assert ask(a, "PING") == "PONG"
    assert a[1].readline() == ""  # server closes the idle connection
finally:
    stop(server)

assert subprocess.run([binary, "--port", "abc"], capture_output=True).returncode == 2
print("integration tests passed")
