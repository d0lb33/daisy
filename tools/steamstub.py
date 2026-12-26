"""SteamStub v3 x64 detection and unpacking for Transplant.

The format handling follows GHFear's Steamstub-v3-Unpacker
(https://github.com/GHFear/Steamstub-v3-Unpacker), used under its
Attribution-NonCommercial 4.0 International license.
"""
import ctypes
import hashlib
import os
import struct
import subprocess
from pathlib import Path


class SteamStubError(Exception):
    pass


def _find_masked(data, signature):
    pattern = []
    mask = []
    for token in signature.split():
        if token == "?":
            pattern.append(0)
            mask.append(False)
        else:
            pattern.append(int(token, 16))
            mask.append(True)
    n = len(pattern)
    for i in range(0, len(data) - n + 1):
        if all(not mask[j] or data[i + j] == pattern[j] for j in range(n)):
            return i
    return -1


def _pe(data):
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise SteamStubError("not a Windows program")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise SteamStubError("PE header is missing or cut short")
    machine, nsec = struct.unpack_from("<HH", data, pe + 4)
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    if opt + 2 > len(data) or struct.unpack_from("<H", data, opt)[0] != 0x20B:
        raise SteamStubError("not a 64-bit PE program")
    sec_off = opt + optsz
    if sec_off + nsec * 40 > len(data):
        raise SteamStubError("section table is cut short")
    sections = []
    for i in range(nsec):
        q = sec_off + i * 40
        name = data[q:q + 8].split(b"\0", 1)[0].decode("latin-1")
        vsize, va, rawsize, rawptr = struct.unpack_from("<IIII", data, q + 8)
        sections.append({"name": name, "vsize": vsize, "va": va, "rawsize": rawsize, "rawptr": rawptr, "header": q})
    return {
        "pe": pe,
        "opt": opt,
        "machine": machine,
        "nsec": nsec,
        "sec_off": sec_off,
        "sections": sections,
        "entry": struct.unpack_from("<I", data, opt + 16)[0],
        "image_base": struct.unpack_from("<Q", data, opt + 24)[0],
        "section_alignment": struct.unpack_from("<I", data, opt + 32)[0],
        "size_of_image": struct.unpack_from("<I", data, opt + 56)[0],
        "checksum_off": opt + 64,
        "num_dirs": struct.unpack_from("<I", data, opt + 108)[0],
        "dirs_off": opt + 112,
    }


def _rva_to_file(pe, data, rva):
    for s in pe["sections"]:
        size = max(s["vsize"], s["rawsize"])
        if s["va"] <= rva < s["va"] + size:
            off = s["rawptr"] + (rva - s["va"])
            if off < len(data):
                return off
            return None
    return rva if rva < len(data) else None


def _version(bind):
    if _find_masked(bind, "E8 00 00 00 00 50 53 51 52 56 57 55 41 50") >= 0:
        if _find_masked(bind, "48 8D 91 ? ? ? ? 48") >= 0:
            return "3.0.0", "x64"
        if _find_masked(bind, "48 8D 91 ? ? ? ? 41") >= 0:
            return "3.1.0", "x64"
        if _find_masked(bind, "48 C7 84 24 ? ? ? ? ? ? ? ? 48") >= 0:
            return "3.1.2", "x64"
        return None, "x64"
    if _find_masked(bind, "E8 00 00 00 00 50 53 51 52 56 57 55 8B 44 24 1C 2D 05 00 00 00 8B CC 83 E4 F0 51 51 51 50") >= 0:
        return None, "x86"
    if _find_masked(bind, "53 51 52 56 57 55 8B EC 81 EC 00 10 00 00 C7") >= 0:
        return None, "x86"
    if _find_masked(bind, "53 51 52 56 57 55 8B EC 81 EC 00 10 00 00 BE") >= 0:
        return None, "x86"
    if _find_masked(bind, "60 81 EC 00 10 00 00 BE ? ? ? ? B9 6A") >= 0:
        return None, "x86"
    return None, None


def _unwrap_header(raw):
    out = bytearray(raw)
    key = struct.unpack_from("<I", out, 0)[0]
    for off in range(4, len(out) - 3, 4):
        val = struct.unpack_from("<I", out, off)[0]
        struct.pack_into("<I", out, off, val ^ key)
        key = val
    return out


def _header(buf, version):
    if len(buf) < (0xD0 if version == "3.0.0" else 0xF0):
        raise SteamStubError("SteamStub header is cut short")
    if version == "3.0.0":
        return {
            "xor_key": struct.unpack_from("<I", buf, 0)[0],
            "signature": struct.unpack_from("<I", buf, 4)[0],
            "image_base": struct.unpack_from("<Q", buf, 8)[0],
            "ep_addr": struct.unpack_from("<I", buf, 16)[0],
            "bind_offset": struct.unpack_from("<I", buf, 20)[0],
            "oep_addr": struct.unpack_from("<I", buf, 28)[0],
            "payload_size": struct.unpack_from("<I", buf, 36)[0],
            "drmp_offset": struct.unpack_from("<I", buf, 40)[0],
            "drmp_size": struct.unpack_from("<I", buf, 44)[0],
            "app_id": struct.unpack_from("<I", buf, 48)[0],
            "flags": struct.unpack_from("<I", buf, 52)[0],
            "bind_vsize": struct.unpack_from("<I", buf, 56)[0],
            "code_addr": struct.unpack_from("<I", buf, 64)[0],
            "code_rawsize": struct.unpack_from("<I", buf, 68)[0],
            "aes_key": bytes(buf[72:104]),
            "aes_iv": bytes(buf[104:120]),
            "stolen": bytes(buf[120:136]),
            "drmp_keys": struct.unpack_from("<4I", buf, 136),
        }
    return {
        "xor_key": struct.unpack_from("<I", buf, 0)[0],
        "signature": struct.unpack_from("<I", buf, 4)[0],
        "image_base": struct.unpack_from("<Q", buf, 8)[0],
        "ep_addr": struct.unpack_from("<Q", buf, 16)[0],
        "bind_offset": struct.unpack_from("<I", buf, 24)[0],
        "oep_addr": struct.unpack_from("<Q", buf, 32)[0],
        "payload_size": struct.unpack_from("<I", buf, 44)[0],
        "drmp_offset": struct.unpack_from("<I", buf, 48)[0],
        "drmp_size": struct.unpack_from("<I", buf, 52)[0],
        "app_id": struct.unpack_from("<I", buf, 56)[0],
        "flags": struct.unpack_from("<I", buf, 60)[0],
        "bind_vsize": struct.unpack_from("<I", buf, 64)[0],
        "code_addr": struct.unpack_from("<Q", buf, 72)[0],
        "code_rawsize": struct.unpack_from("<Q", buf, 80)[0],
        "aes_key": bytes(buf[88:120]),
        "aes_iv": bytes(buf[120:136]),
        "stolen": bytes(buf[136:152]),
        "drmp_keys": struct.unpack_from("<4I", buf, 152),
    }


def inspect_bytes(data):
    try:
        pe = _pe(data)
    except SteamStubError:
        return None
    bind = next((s for s in pe["sections"] if s["name"] == ".bind"), None)
    if not bind:
        return None
    if bind["rawptr"] + bind["rawsize"] > len(data):
        return {"protected": True, "supported": False, "reason": ".bind section is out of bounds"}
    bind_data = data[bind["rawptr"]:bind["rawptr"] + bind["rawsize"]]
    version, arch = _version(bind_data)
    if arch is None:
        return {"protected": True, "supported": False, "reason": "unknown SteamStub version"}
    if arch != "x64":
        return {"protected": True, "supported": False, "architecture": arch, "reason": "only SteamStub v3 x64 is supported"}
    if version is None:
        return {"protected": True, "supported": False, "architecture": arch, "reason": "unknown SteamStub v3 x64 version"}
    if pe["entry"] < 0xF0:
        return {"protected": True, "supported": False, "architecture": arch, "version": version, "reason": "entry point is too low for a SteamStub header"}
    stub_off = _rva_to_file(pe, data, pe["entry"] - 0xF0)
    if stub_off is None:
        return {"protected": True, "supported": False, "architecture": arch, "version": version, "reason": "SteamStub header address is not mapped"}
    size = 0xD0 if version == "3.0.0" else 0xF0
    if stub_off + size > len(data):
        return {"protected": True, "supported": False, "architecture": arch, "version": version, "reason": "SteamStub header is cut short"}
    header = _header(_unwrap_header(data[stub_off:stub_off + size]), version)
    if header["signature"] != 0xC0DEC0DF:
        return {"protected": True, "supported": False, "architecture": arch, "version": version, "reason": "SteamStub header signature did not match"}
    return {
        "protected": True,
        "supported": True,
        "architecture": arch,
        "version": version,
        "app_id": header["app_id"],
        "flags": header["flags"],
        "oep": header["oep_addr"],
        "code_rawsize": header["code_rawsize"],
        "image_base": pe["image_base"],
        "bind_index": pe["sections"].index(bind),
        "encrypted": not bool(header["flags"] & 0x04),
        "header": header,
    }


def inspect(path):
    return inspect_bytes(Path(path).read_bytes())


_CC = None


def _commoncrypto(data, key, iv, ecb):
    global _CC
    if _CC is None:
        lib = ctypes.CDLL("/usr/lib/libSystem.B.dylib")
        lib.CCCrypt.argtypes = [
            ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32,
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
            ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t),
        ]
        lib.CCCrypt.restype = ctypes.c_int32
        _CC = lib
    moved = ctypes.c_size_t()
    src = ctypes.create_string_buffer(data, len(data))
    dst = ctypes.create_string_buffer(len(data))
    ivbuf = None if ecb else ctypes.create_string_buffer(iv, 16)
    options = 0x0001 if ecb else 0
    rc = _CC.CCCrypt(1, 0, options, key, 32, ivbuf, src, len(data), dst, len(data), ctypes.byref(moved))
    if rc != 0 or moved.value != len(data):
        raise SteamStubError(f"AES decryption failed (CommonCrypto status {rc})")
    return dst.raw[:moved.value]


def _openssl_decrypt(data, key, iv, ecb):
    openssl = "/usr/bin/openssl" if os.path.isfile("/usr/bin/openssl") else "openssl"
    cmd = [openssl, "enc", "-d", "-aes-256-ecb" if ecb else "-aes-256-cbc", "-K", key.hex(), "-nopad"]
    if not ecb:
        cmd += ["-iv", iv.hex()]
    r = subprocess.run(cmd, input=data, capture_output=True)
    if r.returncode or len(r.stdout) != len(data):
        raise SteamStubError("AES decryption failed")
    return r.stdout


def _decrypt(data, key, iv=None, ecb=False):
    try:
        return _commoncrypto(data, key, iv, ecb)
    except (OSError, SteamStubError):
        return _openssl_decrypt(data, key, iv, ecb)


def _pkcs7_unpad(data):
    if not data:
        return data
    pad = data[-1]
    if pad == 0 or pad > 16 or pad > len(data):
        return data
    if data[-pad:] != bytes([pad]) * pad:
        return data
    return data[:-pad]


def _checksum(data, checksum_off):
    if len(data) < 0x100:
        return 0
    checksum = 0
    top = 0x100000000
    for i in range(0, len(data) - 3, 4):
        if i == checksum_off:
            continue
        dw = struct.unpack_from("<I", data, i)[0]
        checksum = (checksum & 0xFFFFFFFF) + dw + (checksum >> 32)
        if checksum > top:
            checksum = (checksum & 0xFFFFFFFF) + (checksum >> 32)
    remainder = len(data) & 3
    if remainder:
        last = int.from_bytes(data[len(data) - remainder:], "little")
        if len(data) - remainder != checksum_off:
            checksum = (checksum & 0xFFFFFFFF) + last + (checksum >> 32)
            if checksum > top:
                checksum = (checksum & 0xFFFFFFFF) + (checksum >> 32)
    checksum = (checksum & 0xFFFF) + (checksum >> 16)
    checksum = (checksum & 0xFFFF) + (checksum >> 16)
    checksum &= 0xFFFF
    return (checksum + len(data)) & 0xFFFFFFFF


def unpack_bytes(data, verify=None, expected_appid=None, update_checksum=True,
                 keep_bind=False, remove_certificate=False):
    info = inspect_bytes(data)
    if not info or not info.get("protected"):
        raise SteamStubError("this program is not protected with SteamStub")
    if not info.get("supported"):
        raise SteamStubError(info.get("reason", "this SteamStub version is not supported"))
    if expected_appid is not None and info["app_id"] != expected_appid:
        raise SteamStubError(f"SteamStub AppID {info['app_id']} does not match {expected_appid}")
    if verify is not None:
        if not verify(info["app_id"]):
            raise SteamStubError("Steam ownership was not verified")
    pe = _pe(data)
    out = bytearray(data)
    header = info["header"]
    if info["encrypted"]:
        text = next((s for s in pe["sections"] if s["name"] == ".text"), None)
        if not text:
            raise SteamStubError(".text section was not found")
        ptr, size = text["rawptr"], text["rawsize"]
        if ptr + size > len(out) or size < 16:
            raise SteamStubError(".text section is out of bounds")
        code = bytearray(header["stolen"]) + out[ptr:ptr + size]
        decrypt_len = (len(code) // 16) * 16
        if decrypt_len < 16:
            raise SteamStubError("there is not enough encrypted code to unpack")
        iv = _decrypt(header["aes_iv"], header["aes_key"], ecb=True)
        code[:decrypt_len] = _decrypt(bytes(code[:decrypt_len]), header["aes_key"], iv, ecb=False)
        code = _pkcs7_unpad(code)
        copy_size = min(size - 16, decrypt_len - 16)
        if len(code) < 16 + copy_size:
            raise SteamStubError("decrypted .text section is shorter than expected")
        out[ptr:ptr + 16] = header["stolen"]
        out[ptr + 16:ptr + 16 + copy_size] = code[16:16 + copy_size]
    oep = header["oep_addr"]
    if oep:
        new_ep = oep - pe["image_base"] if oep >= pe["image_base"] else oep
        struct.pack_into("<I", out, pe["opt"] + 16, new_ep & 0xFFFFFFFF)
    if not keep_bind:
        bind_index = info["bind_index"]
        for i in range(bind_index, pe["nsec"] - 1):
            src = pe["sec_off"] + (i + 1) * 40
            dst = pe["sec_off"] + i * 40
            out[dst:dst + 40] = out[src:src + 40]
        struct.pack_into("<H", out, pe["pe"] + 6, pe["nsec"] - 1)
        max_end = 0
        for i in range(pe["nsec"] - 1):
            q = pe["sec_off"] + i * 40
            vsize, va = struct.unpack_from("<II", out, q + 8)
            max_end = max(max_end, va + vsize)
        align = pe["section_alignment"] or 0x1000
        struct.pack_into("<I", out, pe["opt"] + 56, (max_end + align - 1) & ~(align - 1))
    if remove_certificate and pe["num_dirs"] > 4:
        struct.pack_into("<II", out, pe["dirs_off"] + 4 * 8, 0, 0)
    if update_checksum:
        struct.pack_into("<I", out, pe["checksum_off"], _checksum(out, pe["checksum_off"]))
    return bytes(out), info


def unpack_verified(source, destination, expected_appid, verify):
    source = Path(source).resolve()
    destination = Path(destination).resolve()
    if source == destination:
        raise SteamStubError("the unpacked program must be written outside the original game file")
    data = source.read_bytes()
    out, info = unpack_bytes(data, verify=verify, expected_appid=expected_appid)
    destination.parent.mkdir(parents=True, exist_ok=True)
    part = destination.with_name(destination.name + ".part")
    part.write_bytes(out)
    os.replace(part, destination)
    return info


def inspect_folder(folder, exe):
    folder = Path(folder)
    exe_path = Path(exe) if os.path.isabs(str(exe)) else folder / exe
    paths = [exe_path]
    if exe_path.parent.is_dir():
        paths += sorted(p for p in exe_path.parent.iterdir() if p.is_file() and p.suffix.lower() == ".dll")
    out, seen = [], set()
    for path in paths:
        resolved = path.resolve()
        if resolved in seen:
            continue
        seen.add(resolved)
        info = inspect(path)
        if info and info.get("protected"):
            out.append((path, info))
    return out


def prepare_paths(paths, outdir, expected_appid, verify):
    if verify is None:
        raise SteamStubError("Steam ownership verification is required before unpacking")
    items, seen = [], set()
    for raw in paths:
        path = Path(raw).resolve()
        if path in seen:
            continue
        seen.add(path)
        data = path.read_bytes()
        info = inspect_bytes(data)
        if not info or not info.get("protected"):
            continue
        if not info.get("supported"):
            raise SteamStubError(f"{path.name}: {info.get('reason', 'this SteamStub version is not supported')}")
        if not info.get("app_id"):
            raise SteamStubError(f"{path.name}: SteamStub header has no AppID")
        items.append((path, data, info))
    if not items:
        return {}, []
    app_ids = sorted({info["app_id"] for _, _, info in items})
    if len(app_ids) > 1:
        raise SteamStubError("SteamStub modules use different AppIDs: " + ", ".join(map(str, app_ids)))
    app_id = app_ids[0]
    if expected_appid is not None and app_id != expected_appid:
        raise SteamStubError(f"SteamStub AppID {app_id} does not match {expected_appid}")
    versions = sorted({info["version"] for _, _, info in items})
    print(f"SteamStub v{'/'.join(versions)} x64: verifying Steam ownership for AppID {app_id}", flush=True)
    if not verify(app_id):
        raise SteamStubError("Steam ownership was not verified")
    out_root = Path(outdir) / "unpacked"
    used, mapping, infos = {}, {}, []
    for path, data, info in items:
        destination = out_root / path.name
        if destination.name in used and used[destination.name] != path:
            tag = hashlib.sha1(str(path).encode()).hexdigest()[:8]
            destination = out_root / f"{path.stem}-{tag}{path.suffix}"
        used[destination.name] = path
        out, _ = unpack_bytes(data, verify=None, expected_appid=app_id)
        destination.parent.mkdir(parents=True, exist_ok=True)
        part = destination.with_name(destination.name + ".part")
        part.write_bytes(out)
        os.replace(part, destination)
        print(f"Unpacked {path.name} to {destination}", flush=True)
        mapping[str(path)] = str(destination)
        infos.append(info)
    return mapping, infos


def prepare_for_build(exe_path, outdir, expected_appid, verify):
    mapping, infos = prepare_paths([exe_path], outdir, expected_appid, verify)
    if not infos:
        return exe_path, None
    return mapping[str(Path(exe_path).resolve())], infos[0]
