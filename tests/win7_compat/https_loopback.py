"""在本机用临时自签名证书验证系统信任校验，不导入证书，也不发送用户内容。"""
import argparse
import os
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import threading


def verify(probe, openssl):
    with tempfile.TemporaryDirectory() as work, socket.socket() as server:
        root = Path(work)
        cert, key = root / "fixture.pem", root / "fixture.key"
        subprocess.run([openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                        "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                        "-days", "1", "-keyout", key, "-out", cert],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(cert, key)
        server.bind(("127.0.0.1", 0))
        server.listen(5)
        server.settimeout(0.2)
        attempts = []
        stop = threading.Event()

        def serve():
            while not stop.is_set():
                try:
                    client, _ = server.accept()
                except socket.timeout:
                    continue
                with client:
                    client.settimeout(4)
                    try:
                        with context.wrap_socket(client, server_side=True) as stream:
                            attempts.append("accepted" if stream.recv(1024) else "closed")
                    except (ssl.SSLError, ConnectionError):
                        attempts.append("rejected")

        worker = threading.Thread(target=serve)
        worker.start()
        try:
            env = dict(os.environ, NO_PROXY="*", no_proxy="*")
            subprocess.run([probe.resolve(), str(server.getsockname()[1])], check=True, cwd=root,
                           timeout=20, env=env)
        finally:
            stop.set()
            worker.join()
        if len(attempts) < 3 or any(event == "accepted" for event in attempts):
            raise RuntimeError(f"Unexpected TLS attempts: {attempts}")
        print(f"PASS {len(attempts)} local TLS attempts, no application data accepted")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--openssl", default="openssl")
    args = parser.parse_args()
    verify(args.probe, args.openssl)
