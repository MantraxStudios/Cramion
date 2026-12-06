#!/usr/bin/env python3
"""Prueba de humo de cramion_api.py: arranca un servidor temporal y recorre
registro, login, paquete, subida por trozos, descarga (con Range), admin y
has_code (paquetes con codigo C++, tambien en una base de antes).

    python3 test_api.py
"""

import json
import sqlite3
import struct
import sys
import tempfile
import threading
import urllib.error
import urllib.request
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import cramion_api as api  # noqa: E402


def fake_crwpack(name: str, version: str, payload: bytes, files=None, break_index=False) -> bytes:
    """Un .crwpack con el indice de verdad (CWIX + CRC32) y el contenido guardado
    en un bloque. `files`: rutas dentro del paquete (el contenido se reparte)."""
    files = files or ["Rocas/roca.bin"]
    manifest = json.dumps({"format": 1, "name": name, "version": version, "dependencies": {"com.base": "1.0.0"}}).encode()
    index = b"CWIX" + struct.pack("<I", len(files))
    offset = 0
    for i, path in enumerate(files):
        size = len(payload) - offset if i == len(files) - 1 else 0
        raw = path.encode("utf-8")
        index += struct.pack("<H", len(raw)) + raw + struct.pack("<QQ", offset, size)
        offset += size
    index += struct.pack("<Q", 1) + struct.pack("<QIIII", api.CRW_HEADER.size + len(manifest), len(payload), len(payload),
                                                zlib.crc32(payload), 0)
    index += struct.pack("<I", zlib.crc32(index) ^ (1 if break_index else 0))
    header = api.CRW_HEADER.pack(api.CRW_MAGIC, 1, 0, 1 << 20, len(files), 1, len(payload),
                                 api.CRW_HEADER.size, len(manifest), len(index), api.CRW_HEADER.size + len(manifest) + len(payload))
    return header + manifest + payload + index


def main():
    tmp = tempfile.mkdtemp(prefix="crw-api-")
    args = api.argparse.Namespace(static="", cors="*", superadmin="root@cramion.test", max_package_mb=64, quota_mb=100,
                                  trust_proxy=False, quiet=True)
    store = api.Store(Path(tmp))
    srv = api.Server(("127.0.0.1", 0), api.make_handler(store, args))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = "http://127.0.0.1:%d/api" % srv.server_address[1]

    def call(method, path, body=None, token=None, raw=None, headers=None, expect=200):
        data = raw if raw is not None else (json.dumps(body).encode() if body is not None else None)
        req = urllib.request.Request(base + path, data=data, method=method, headers=headers or {})
        if body is not None:
            req.add_header("Content-Type", "application/json")
        if token:
            req.add_header("Authorization", "Bearer " + token)
        try:
            with urllib.request.urlopen(req) as r:
                status, out = r.status, r.read()
        except urllib.error.HTTPError as e:
            status, out = e.code, e.read()
        assert status == expect, "%s %s -> %d (esperaba %d): %s" % (method, path, status, expect, out[:300])
        ctype = "json"
        try:
            return json.loads(out)
        except ValueError:
            _ = ctype
            return out

    assert call("GET", "/health")["ok"]
    root = call("POST", "/auth/register", {"username": "root", "email": "root@cramion.test", "password": "supersecreta"}, expect=201)
    assert root["user"]["role"] == "superadmin"
    bob = call("POST", "/auth/register", {"username": "bob", "email": "bob@x.test", "password": "contrasena1"}, expect=201)
    call("POST", "/auth/register", {"username": "bob", "email": "otro@x.test", "password": "contrasena1"}, expect=409)
    call("POST", "/auth/login", {"login": "bob", "password": "mal"}, expect=401)
    tb = call("POST", "/auth/login", {"login": "bob@x.test", "password": "contrasena1"})["token"]
    assert call("GET", "/auth/me", token=tb)["user"]["username"] == "bob"

    call("POST", "/packages", {"name": "com.bob.rocas", "display_name": "Rocas", "category": "3d", "tags": "roca, piedra"},
         token=tb, expect=201)
    call("POST", "/packages", {"name": "Mal Nombre", "display_name": "x"}, token=tb, expect=400)
    # Sin versiones no sale en el catalogo publico.
    assert call("GET", "/packages")["total"] == 0

    payload = bytes(range(256)) * 50000  # ~12 MB: dos trozos
    for ver in ("1.0.0", "1.1.0"):
        pack = fake_crwpack("com.bob.rocas", ver, payload)
        up = call("POST", "/packages/com.bob.rocas/uploads", {"version": ver, "size": len(pack), "changelog": "v" + ver},
                  token=tb, expect=201)
        off = 0
        while off < len(pack):
            chunk = pack[off:off + up["chunk_size"]]
            call("PUT", "/uploads/%s?offset=%d" % (up["upload_id"], off), raw=chunk, token=tb,
                 headers={"Content-Type": "application/octet-stream"})
            off += len(chunk)
        v = call("POST", "/uploads/%s/finish" % up["upload_id"], token=tb, expect=201)["version"]
        assert v["version"] == ver and v["dependencies"] == {"com.base": "1.0.0"}
        assert v["has_code"] is False, v  # solo assets: sin codigo C++

    # Nombre equivocado dentro del .crwpack.
    bad = fake_crwpack("com.otro", "2.0.0", b"x")
    up = call("POST", "/packages/com.bob.rocas/uploads", {"version": "2.0.0", "size": len(bad)}, token=tb, expect=201)
    call("PUT", "/uploads/%s?offset=0" % up["upload_id"], raw=bad, token=tb)
    call("POST", "/uploads/%s/finish" % up["upload_id"], token=tb, expect=400)

    lst = call("GET", "/packages?q=piedra")
    assert lst["total"] == 1 and lst["packages"][0]["latest"]["version"] == "1.1.0", lst
    det = call("GET", "/packages/com.bob.rocas")["package"]
    assert [v["version"] for v in det["versions"]] == ["1.1.0", "1.0.0"]

    data = call("GET", "/packages/com.bob.rocas/versions/1.0.0/download")
    assert data == fake_crwpack("com.bob.rocas", "1.0.0", payload)
    part = call("GET", "/packages/com.bob.rocas/versions/latest/download", headers={"Range": "bytes=8-11"}, expect=206)
    assert part == struct.pack("<I", 1)

    # Retirar la ultima: "latest" pasa a ser la anterior; la retirada se sigue pudiendo bajar.
    call("PATCH", "/packages/com.bob.rocas/versions/1.1.0", {"yanked": True}, token=tb)
    assert call("GET", "/packages/com.bob.rocas")["package"]["latest"]["version"] == "1.0.0"
    call("GET", "/packages/com.bob.rocas/versions/1.1.0/download")

    # Admin.
    call("GET", "/admin/stats", token=tb, expect=403)
    tr = root["token"]
    st = call("GET", "/admin/stats", token=tr)
    assert st["users"] == 2 and st["versions"] == 2 and st["downloads"] >= 2, st
    bob_id = bob["user"]["id"]
    call("PATCH", "/admin/users/%d" % bob_id, {"banned": True}, token=tr)
    call("GET", "/auth/me", token=tb, expect=401)
    call("PATCH", "/admin/users/%d" % bob_id, {"banned": False, "role": "admin"}, token=tr)
    call("PATCH", "/admin/packages/com.bob.rocas", {"featured": True}, token=tr)
    assert call("GET", "/admin/packages", token=tr)["packages"][0]["featured"]
    assert len(call("GET", "/admin/log", token=tr)["log"]) > 3
    call("DELETE", "/packages/com.bob.rocas", token=tr)
    call("GET", "/packages/com.bob.rocas", expect=404)

    # Codigo C++ (has_code): la web lo marca y el editor pide permiso.
    tb = call("POST", "/auth/login", {"login": "bob", "password": "contrasena1"})["token"]  # el baneo cerro su sesion

    def publish(name, ver, pack, expect=201):
        up = call("POST", "/packages/%s/uploads" % name, {"version": ver, "size": len(pack)}, token=tb, expect=201)
        call("PUT", "/uploads/%s?offset=0" % up["upload_id"], raw=pack, token=tb)
        return call("POST", "/uploads/%s/finish" % up["upload_id"], token=tb, expect=expect)

    call("POST", "/packages", {"name": "com.bob.scripts", "display_name": "Scripts", "category": "scripts"}, token=tb, expect=201)
    code_files = ["Scripts/Roca.cpp", "Scripts/Roca.h", "Texturas/roca.png"]
    v = publish("com.bob.scripts", "1.0.0", fake_crwpack("com.bob.scripts", "1.0.0", b"codigo", code_files))["version"]
    assert v["has_code"] is True, v
    assert call("GET", "/packages/com.bob.scripts")["package"]["latest"]["has_code"] is True
    assert call("GET", "/packages?category=scripts")["packages"][0]["latest"]["has_code"] is True
    # Un .crwpack con el indice roto no se publica (el editor no lo abriria).
    bad = publish("com.bob.scripts", "1.0.1", fake_crwpack("com.bob.scripts", "1.0.1", b"x", code_files, True), expect=400)
    assert bad["code"] == "bad_pack", bad
    assert api.is_code_file("A/B.HPP") and api.is_code_file("x.inl") and not api.is_code_file("x.png")
    assert not api.is_code_file(".h") and not api.is_code_file("cpp")
    srv.shutdown()
    # Informes de cierre de los juegos (su propio servidor temporal).
    assert api.crash_selftest(), "fallo el selftest de informes de cierre"

    # Una base de antes (sin la columna has_code): se anade y se rellena con
    # el indice de los .crwpack ya subidos.
    old = Path(tempfile.mkdtemp(prefix="crw-api-old-"))
    con = sqlite3.connect(old / "cramion.db")
    con.executescript(api.SCHEMA.replace("  has_code INTEGER,\n", ""))
    assert "has_code" not in [r[1] for r in con.execute("PRAGMA table_info(versions)")]
    con.execute("INSERT INTO users(id, username, email, pass_hash, created_at) VALUES (1, 'ana', 'ana@x.test', 'x', 0)")
    con.execute("INSERT INTO packages(id, name, display_name, owner_id, created_at, updated_at) VALUES (1, 'com.ana.cpp', 'C', 1, 0, 0)")
    con.execute("INSERT INTO packages(id, name, display_name, owner_id, created_at, updated_at) VALUES (2, 'com.ana.arte', 'A', 1, 0, 0)")
    for pid, ver in ((1, "1.0.0"), (2, "1.0.0"), (2, "2.0.0")):
        con.execute("INSERT INTO versions(package_id, version, size, sha256, created_at) VALUES (?, ?, 1, 'x', 0)", (pid, ver))
    con.commit()
    con.close()
    (old / "packages" / "com.ana.cpp").mkdir(parents=True)
    (old / "packages" / "com.ana.arte").mkdir(parents=True)
    (old / "packages" / "com.ana.cpp" / "1.0.0.crwpack").write_bytes(fake_crwpack("com.ana.cpp", "1.0.0", b"c", ["a.cpp"]))
    (old / "packages" / "com.ana.arte" / "1.0.0.crwpack").write_bytes(fake_crwpack("com.ana.arte", "1.0.0", b"a", ["a.png"]))
    migrated = api.Store(old)  # 2.0.0 de com.ana.arte no tiene archivo: se queda en null
    rows = {(r["package_id"], r["version"]): r["has_code"] for r in migrated.db().execute("SELECT * FROM versions")}
    assert rows == {(1, "1.0.0"): 1, (2, "1.0.0"): 0, (2, "2.0.0"): None}, rows
    assert api.version_json(migrated.db().execute("SELECT * FROM versions WHERE package_id = 2 AND version = '2.0.0'").fetchone())["has_code"] is None
    print("OK: todas las pruebas de la API pasaron (%s)" % tmp)


if __name__ == "__main__":
    main()
