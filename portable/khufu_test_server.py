import http.server
import json
import struct
import subprocess
import sys
import threading
import zlib


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))


def tile(level, col, row, cropped=False, wrong=False):
    width, height = 3, 2
    if cropped and level == 1:
        width, height = min(width, 5 - col * 3), min(height, 3 - row * 2)
    if wrong:
        width = 1
    color = 100 if level == 1 else 10
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            rows.extend((col * 3 + x, row * 2 + y, color, 255))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b""))


levels = [{"index": 0, "width": 2, "height": 1},
          {"index": 1, "width": 5, "height": 3}]
image = {"tiled": True, "tilewidth": 3, "tileheight": 2, "nlevels": 2, "levels": levels}
catalog = {"pyramid": image, "not tiled": {"tiled": False, "nlevels": 1,
                                            "levels": [levels[0]]},
           "unsafe id": image, "bad": {"tiled": True}}


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        path = self.path.split("/")
        body = None
        if self.path in ("/base/info", "/broken/info", "/cropped/info", "/wrong/info"):
            body = json.dumps(catalog).encode()
        elif self.path == "/empty/info":
            body = b"null"
        elif self.path == "/invalid/info":
            body = b"{broken"
        elif self.path == "/bad-levels/info":
            body = json.dumps({"bad": {**image, "levels": [levels[0], levels[0]]}}).encode()
        elif self.path == "/oversized/info":
            body = b" " * (1024 * 1024 + 1)
        elif len(path) == 7 and path[1] in ("base", "cropped", "wrong") and path[2:4] == ["tile", "pyramid"]:
            level, col, row = int(path[4]), int(path[5]), int(path[6][:-4])
            body = tile(level, col, row, cropped=path[1] == "cropped", wrong=path[1] == "wrong")
        if body is None:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, format, *args):
        pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
thread = threading.Thread(target=server.serve_forever)
thread.start()
try:
    result = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}"], check=False)
finally:
    server.shutdown()
    thread.join()
    server.server_close()
sys.exit(result.returncode)
