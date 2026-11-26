#!/usr/bin/env python3
"""One-time CI setup: let GitHub Actions build FBX2Spine without making the FBX SDK public.

The FBX SDK is proprietary Autodesk software. It must not be committed to this
(public) repository, and Autodesk only hands it out behind a login, so a clean
CI runner cannot obtain it on its own. This script removes that obstacle in one
go, using the GitHub login that Git Credential Manager already stores on this
machine. It

  1. builds a minimal SDK archive from your local SDK install
     (headers + the x64 /MD import libraries + libfbxsdk.dll);
  2. creates a PRIVATE repository <owner>/<sdk-repo> and pushes the archive there;
  3. registers a read-only deploy key on that private repository and stores the
     private half as the secret FBX_SDK_SSH_KEY of the FBX2Spine repository;
  4. stores the private repository's SSH URL as the variable FBX_SDK_REPO.

From then on, pushing a tag is all it takes: the release workflow clones the
private repository with that key and builds the executables.

Security notes
  * The login token is kept in memory only. It is sent to api.github.com and
    github.com and is never printed or written to disk.
  * The token itself is NOT handed to CI. CI only receives a deploy key that can
    read the one private repository holding the SDK - nothing else.
  * The script refuses to upload the SDK to a repository that is not private.

Usage (from anywhere; run it in the terminal where `git push` works):
    python scripts/setup_fbx_sdk_secret.py

Options:
    --sdk-dir DIR     FBX SDK install directory (the folder with include/ and lib/).
                      Default: newest FBX SDK under the usual Autodesk install locations.
    --zip FILE        build the archive from an existing full SDK zip instead of --sdk-dir
    --owner NAME      GitHub user/org owning the FBX2Spine repository
                      (default: taken from the `origin` remote of this checkout)
    --repo NAME       FBX2Spine repository name (default: from the `origin` remote)
    --sdk-repo NAME   name of the private SDK repository (default: fbx-sdk-private)
    --login NAME      GitHub account whose stored login to use (default: --owner)
    --token-env NAME  read the GitHub token from this environment variable instead of
                      asking Git Credential Manager (for a fine-grained PAT)
    --dry-run         only build the archive and show what would happen; no network calls

Requirements: Python 3.8+ and git. No third-party packages.
"""

import argparse
import base64
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

API_VERSION = "2022-11-28"
SECRET_NAME = "FBX_SDK_SSH_KEY"
VARIABLE_NAME = "FBX_SDK_REPO"
KEY_TITLE = "fbx2spine-ci"
MAX_GITHUB_FILE_BYTES = 100 * 1024 * 1024 - 1024  # GitHub refuses files of 100 MiB and above

# Everything the CMake build links against or ships; the rest of the SDK is not needed.
SDK_LIB_FILES = (
    "lib/x64/release/libfbxsdk-md.lib",
    "lib/x64/release/libxml2-md.lib",
    "lib/x64/release/zlib-md.lib",
    "lib/x64/release/libfbxsdk.dll",
)

# Test hooks (the automated local test points them at a mock server); normally unused.
API_URL = os.environ.get("FBX_SETUP_API_URL", "https://api.github.com").rstrip("/")
GIT_URL_PREFIX = os.environ.get("FBX_SETUP_GIT_URL_PREFIX", "https://github.com").rstrip("/")
GIT_SSH_HOST = os.environ.get("FBX_SETUP_GIT_SSH_HOST", "github.com")


class SetupError(Exception):
    """A problem the user can act on."""


def info(message):
    print(message, flush=True)


# ---------------------------------------------------------------------------
# 1. Minimal SDK archive
# ---------------------------------------------------------------------------

def find_sdk_dir():
    """Newest FBX SDK under the Autodesk install location on every local drive."""
    candidates = []
    for letter in "ABCDEFGHIJKLMNOPQRSTUVWXYZ":
        for program_files in ("Program Files", "Program Files (x86)"):
            base = Path(f"{letter}:/") / program_files / "Autodesk" / "FBX" / "FBX SDK"
            if base.is_dir():
                candidates.extend(p for p in base.iterdir() if (p / "include" / "fbxsdk.h").is_file())
    if not candidates:
        raise SetupError(
            "No FBX SDK installation was found. Pass --sdk-dir <SDK directory> "
            "or --zip <full SDK zip>.")
    return max(candidates, key=lambda p: tuple(int(n) for n in re.findall(r"\d+", p.name)))


def build_minimal_zip(sdk_dir, source_zip, out_path):
    """Write the minimal archive. Returns (uncompressed bytes, [missing files], version)."""
    missing = []
    with zipfile.ZipFile(out_path, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as dst:
        if sdk_dir is not None:
            sdk_dir = Path(sdk_dir)
            if not (sdk_dir / "include" / "fbxsdk.h").is_file():
                raise SetupError(f"{sdk_dir} does not look like an FBX SDK root (no include/fbxsdk.h).")
            version = sdk_dir.name
            members = []
            for root, dirs, files in os.walk(sdk_dir / "include"):
                dirs.sort()
                for name in sorted(files):
                    full = Path(root) / name
                    members.append((full, full.relative_to(sdk_dir).as_posix()))
            for rel in SDK_LIB_FILES:
                if (sdk_dir / rel).is_file():
                    members.append((sdk_dir / rel, rel))
                else:
                    missing.append(rel)
            # A stable member order makes the archive byte-identical on re-runs.
            for full, arcname in sorted(members, key=lambda pair: pair[1]):
                dst.write(full, arcname)
        else:
            with zipfile.ZipFile(source_zip) as src:
                names = sorted(n for n in src.namelist() if not n.endswith("/"))
                header = next((n for n in names if n.endswith("include/fbxsdk.h")), None)
                if header is None:
                    raise SetupError(f"{source_zip}: include/fbxsdk.h was not found inside the zip.")
                prefix = header[: -len("include/fbxsdk.h")]
                found = re.search(r"\d+\.\d+\.\d+", Path(source_zip).stem)
                version = found.group(0) if found else "sdk"
                present = set()
                for name in names:
                    rel = name[len(prefix):]
                    if rel.startswith("include/") or rel in SDK_LIB_FILES:
                        dst.writestr(rel, src.read(name))
                        present.add(rel)
                missing = [rel for rel in SDK_LIB_FILES if rel not in present]
        total = sum(item.file_size for item in dst.infolist())
    return total, missing, version


# ---------------------------------------------------------------------------
# Crypto for the deploy key / secret steps (pure stdlib)
#   Curve25519 (RFC 7748) + Ed25519 public-key derivation -> an SSH key pair
#   libsodium-compatible "sealed box"                  -> GitHub Actions secret
# ---------------------------------------------------------------------------

_P25519 = 2 ** 255 - 19


def _x25519(scalar, u_coordinate):
    k = bytearray(scalar)
    k[0] &= 248
    k[31] &= 127
    k[31] |= 64
    k = int.from_bytes(bytes(k), "little")
    x1 = int.from_bytes(u_coordinate, "little") & ((1 << 255) - 1)
    x2, z2, x3, z3, swap = 1, 0, x1, 1, 0
    for bit in range(254, -1, -1):
        k_t = (k >> bit) & 1
        swap ^= k_t
        if swap:
            x2, x3, z2, z3 = x3, x2, z3, z2
        swap = k_t
        a = (x2 + z2) % _P25519
        aa = a * a % _P25519
        b = (x2 - z2) % _P25519
        bb = b * b % _P25519
        e = (aa - bb) % _P25519
        c = (x3 + z3) % _P25519
        d = (x3 - z3) % _P25519
        da = d * a % _P25519
        cb = c * b % _P25519
        x3 = pow(da + cb, 2, _P25519)
        z3 = x1 * pow(da - cb, 2, _P25519) % _P25519
        x2 = aa * bb % _P25519
        z2 = e * (aa + 121665 * e) % _P25519
    if swap:
        x2, z2 = x3, z3
    return (x2 * pow(z2, _P25519 - 2, _P25519) % _P25519).to_bytes(32, "little")


_ED_P = 2 ** 255 - 19
_ED_D = -121665 * pow(121666, _ED_P - 2, _ED_P) % _ED_P
_ED_BASE_Y = 4 * pow(5, _ED_P - 2, _ED_P) % _ED_P


def _edwards_add(p, q):
    x1, y1 = p
    x2, y2 = q
    t = _ED_D * x1 * x2 % _ED_P * y1 % _ED_P * y2 % _ED_P
    return (((x1 * y2 + x2 * y1) % _ED_P) * pow(1 + t, _ED_P - 2, _ED_P) % _ED_P,
            ((y1 * y2 + x1 * x2) % _ED_P) * pow(1 - t, _ED_P - 2, _ED_P) % _ED_P)


def _edwards_multiply(scalar, point):
    result = (0, 1)
    addend = point
    while scalar:
        if scalar & 1:
            result = _edwards_add(result, addend)
        addend = _edwards_add(addend, addend)
        scalar >>= 1
    return result


def _ed25519_public_key(seed):
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little") & ((1 << 254) - 8)
    a |= 1 << 254
    base_y = _ED_BASE_Y
    base_x2 = (base_y * base_y - 1) * pow(_ED_D * base_y * base_y + 1, _ED_P - 2, _ED_P) % _ED_P
    base_x = pow(base_x2, (_ED_P + 3) // 8, _ED_P)
    if (base_x * base_x - base_x2) % _ED_P:
        base_x = base_x * pow(2, (_ED_P - 1) // 4, _ED_P) % _ED_P
    if base_x & 1:  # the base point is the root with even x
        base_x = _ED_P - base_x
    x, y = _edwards_multiply(a, (base_x, base_y))
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def generate_openssh_ed25519_key(comment):
    """Returns (private key file text, public key line) for a fresh ed25519 key."""
    def ssh_string(data):
        return struct.pack(">I", len(data)) + data

    seed = os.urandom(32)
    public = _ed25519_public_key(seed)
    public_blob = ssh_string(b"ssh-ed25519") + ssh_string(public)
    check = os.urandom(4)
    private = (check + check + public_blob + ssh_string(seed + public)
               + ssh_string(comment.encode()))
    pad = 1
    while len(private) % 8:
        private += bytes([pad])
        pad += 1
    blob = (b"openssh-key-v1\x00" + ssh_string(b"none") + ssh_string(b"none") + ssh_string(b"")
            + struct.pack(">I", 1) + ssh_string(public_blob) + ssh_string(private))
    encoded = base64.b64encode(blob).decode()
    lines = [encoded[i:i + 70] for i in range(0, len(encoded), 70)]
    private_text = ("-----BEGIN OPENSSH PRIVATE KEY-----\n" + "\n".join(lines)
                    + "\n-----END OPENSSH PRIVATE KEY-----\n")
    public_text = "ssh-ed25519 " + base64.b64encode(public_blob).decode() + " " + comment
    return private_text, public_text


_MASK32 = 0xFFFFFFFF
_SIGMA = (0x61707865, 0x3320646E, 0x79622D32, 0x6B206574)


def _rotl32(value, bits):
    value &= _MASK32
    return ((value << bits) | (value >> (32 - bits))) & _MASK32


def _salsa20_rounds(state):
    """20 rounds (10 double rounds) of Salsa20; returns the state without the feed-forward."""
    x = list(state)

    def quarter(a, b, c, d):
        x[b] ^= _rotl32(x[a] + x[d], 7)
        x[c] ^= _rotl32(x[b] + x[a], 9)
        x[d] ^= _rotl32(x[c] + x[b], 13)
        x[a] ^= _rotl32(x[d] + x[c], 18)

    for _ in range(10):
        quarter(0, 4, 8, 12)
        quarter(5, 9, 13, 1)
        quarter(10, 14, 2, 6)
        quarter(15, 3, 7, 11)
        quarter(0, 1, 2, 3)
        quarter(5, 6, 7, 4)
        quarter(10, 11, 8, 9)
        quarter(15, 12, 13, 14)
    return x


# Salsa20 state layout: constants at 0/5/10/15, the key at 1-4 and 11-14,
# nonce (and block counter) at 6-9.
def _salsa20_state(key, words6_9):
    k = struct.unpack("<8I", key)
    return (_SIGMA[0], k[0], k[1], k[2], k[3], _SIGMA[1],
            *words6_9,
            _SIGMA[2], k[4], k[5], k[6], k[7], _SIGMA[3])


def _salsa20_stream(key, nonce8, n_blocks):
    n = struct.unpack("<2I", nonce8)
    out = bytearray()
    for counter in range(n_blocks):
        state = _salsa20_state(key, (n[0], n[1], counter & _MASK32, counter >> 32 & _MASK32))
        x = _salsa20_rounds(state)
        out += struct.pack("<16I", *[(x[i] + state[i]) & _MASK32 for i in range(16)])
    return bytes(out)


def _hsalsa20(key, nonce16):
    """HSalsa20: like the Salsa20 core but without the feed-forward addition."""
    x = _salsa20_rounds(_salsa20_state(key, struct.unpack("<4I", nonce16)))
    return struct.pack("<8I", x[0], x[5], x[10], x[15], x[6], x[7], x[8], x[9])


def _poly1305(message, key):
    r = int.from_bytes(key[:16], "little") & 0x0FFFFFFC0FFFFFFC0FFFFFFC0FFFFFFF
    s = int.from_bytes(key[16:32], "little")
    prime = (1 << 130) - 5
    accumulator = 0
    for i in range(0, len(message), 16):
        block = int.from_bytes(message[i:i + 16] + b"\x01", "little")
        accumulator = (accumulator + block) * r % prime
    return ((accumulator + s) & ((1 << 128) - 1)).to_bytes(16, "little")


def _secretbox(message, nonce, key):
    """XSalsa20-Poly1305, i.e. crypto_secretbox without the leading zero bytes."""
    stream = _salsa20_stream(_hsalsa20(key, nonce[:16]), nonce[16:], (len(message) + 32 + 63) // 64)
    cipher = bytes(m ^ s for m, s in zip(message, stream[32:]))
    return _poly1305(cipher, stream[:32]) + cipher


def sealed_box_seal(message, recipient_public_key):
    """crypto_box_seal: what `PUT /actions/secrets/{name}` expects as encrypted_value."""
    ephemeral_secret = os.urandom(32)
    ephemeral_public = _x25519(ephemeral_secret, (9).to_bytes(32, "little"))
    nonce = hashlib.blake2b(ephemeral_public + recipient_public_key, digest_size=24).digest()
    shared = _x25519(ephemeral_secret, recipient_public_key)
    key = _hsalsa20(shared, bytes(16))
    return ephemeral_public + _secretbox(message, nonce, key)


# ---------------------------------------------------------------------------
# GitHub API and git helpers
# ---------------------------------------------------------------------------

class GitHub:
    def __init__(self, token):
        self._token = token

    def call(self, method, path, body=None, expected=(200, 201, 204)):
        data = json.dumps(body).encode() if body is not None else None
        request = urllib.request.Request(API_URL + path, data=data, method=method)
        request.add_header("Authorization", "Bearer " + self._token)
        request.add_header("Accept", "application/vnd.github+json")
        request.add_header("X-GitHub-Api-Version", API_VERSION)
        request.add_header("User-Agent", "fbx2spine-sdk-setup")
        if data is not None:
            request.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(request, timeout=120) as response:
                status, raw = response.status, response.read()
        except urllib.error.HTTPError as error:
            status, raw = error.code, error.read()
        except urllib.error.URLError as error:
            raise SetupError(f"Cannot reach {API_URL}: {error.reason}") from None
        if status not in expected:
            try:
                detail = json.loads(raw).get("message", "")
            except ValueError:
                detail = raw[:300].decode("utf-8", "replace")
            hint = ""
            if status in (401, 403):
                hint = (" The login has no permission for this. If Git Credential Manager signed "
                        "in with the wrong account, remove the stored credential and run again.")
            raise SetupError(f"{method} {path} -> HTTP {status}: {detail}.{hint}")
        return json.loads(raw) if raw.strip() else None


def run_git(args, cwd=None, extra_env=None):
    env = dict(os.environ)
    env["GIT_TERMINAL_PROMPT"] = "0"
    env.update(extra_env or {})
    result = subprocess.run(["git"] + args, cwd=cwd, env=env, capture_output=True)
    if result.returncode != 0:
        tail = (result.stdout + result.stderr).decode("utf-8", "replace")[-1500:]
        raise SetupError("`git " + " ".join(args[:3]) + "` failed:\n" + tail)
    return result.stdout.decode("utf-8", "replace").strip()


def read_token(login, token_env):
    """The GitHub token: from an environment variable, or from Git Credential Manager."""
    if token_env:
        token = os.environ.get(token_env)
        if not token:
            raise SetupError(f"Environment variable {token_env} is not set.")
        return token
    request = "protocol=https\nhost=github.com\n" + (f"username={login}\n" if login else "") + "\n"
    try:
        result = subprocess.run(["git", "credential", "fill"], input=request.encode(),
                                capture_output=True, timeout=600)
    except OSError:
        raise SetupError("`git` was not found on PATH.") from None
    if result.returncode == 0:
        for line in result.stdout.decode("utf-8", "replace").splitlines():
            if line.startswith("password="):
                return line[len("password="):]
    raise SetupError(
        "Git Credential Manager did not return a GitHub login for "
        f"'{login or 'github.com'}'. Sign in once by running `git push` in your checkout, "
        "or provide a token with --token-env.")


def git_auth_env(token, user_name, user_email):
    """Environment that makes git authenticate over HTTPS with the token (and nothing else)."""
    basic = base64.b64encode(("x-access-token:" + token).encode()).decode()
    return {
        "GIT_CONFIG_COUNT": "3",
        "GIT_CONFIG_KEY_0": "http.https://github.com/.extraheader",
        "GIT_CONFIG_VALUE_0": "AUTHORIZATION: basic " + basic,
        "GIT_CONFIG_KEY_1": "credential.helper",
        "GIT_CONFIG_VALUE_1": "",
        "GIT_CONFIG_KEY_2": "core.autocrlf",
        "GIT_CONFIG_VALUE_2": "false",
        "GIT_AUTHOR_NAME": user_name,
        "GIT_AUTHOR_EMAIL": user_email,
        "GIT_COMMITTER_NAME": user_name,
        "GIT_COMMITTER_EMAIL": user_email,
    }


def default_repo_from_origin():
    """(owner, repo) parsed from this checkout's `origin` remote, or (None, None)."""
    root = Path(__file__).resolve().parent.parent
    try:
        url = run_git(["remote", "get-url", "origin"], cwd=str(root))
    except SetupError:
        return None, None
    match = re.search(r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?/?$", url)
    return (match.group(1), match.group(2)) if match else (None, None)


# ---------------------------------------------------------------------------
# 2-4. Private repository, deploy key, secret and variable
# ---------------------------------------------------------------------------

def ensure_private_repo(gh, owner, name):
    repo = gh.call("GET", f"/repos/{owner}/{name}", expected=(200, 404))
    if repo is None or "id" not in repo:
        info(f"  creating private repository {owner}/{name}")
        gh.call("POST", "/user/repos", {
            "name": name,
            "private": True,
            "description": "Private storage of the FBX SDK archive used by the fbx2spine "
                           "release CI. Autodesk proprietary software - never make this public.",
        }, expected=(201,))
        repo = gh.call("GET", f"/repos/{owner}/{name}")
    if not repo.get("private"):
        raise SetupError(
            f"{owner}/{name} already exists and is PUBLIC. The FBX SDK must not be published, "
            "so this script refuses to use it. Pick another name with --sdk-repo.")
    return repo


def archives_equivalent(left, right):
    """Same SDK files and sizes, regardless of member order or zip timestamps."""
    with zipfile.ZipFile(left) as a, zipfile.ZipFile(right) as b:
        return ({i.filename: i.file_size for i in a.infolist()}
                == {i.filename: i.file_size for i in b.infolist()})


def push_archive(token, user, repo_url, archive, version):
    """Commit the archive (plus a README) to the SDK repository. Keeps existing history."""
    env = git_auth_env(token, f"{user['login']} (fbx2spine setup)",
                       f"{user['id']}+{user['login']}@users.noreply.github.com")
    with tempfile.TemporaryDirectory(prefix="fbx2spine-sdk-push-") as tmp:
        work = Path(tmp) / "repo"
        work.mkdir()
        run_git(["init", "-q"], cwd=str(work))
        run_git(["symbolic-ref", "HEAD", "refs/heads/main"], cwd=str(work))
        run_git(["remote", "add", "origin", repo_url], cwd=str(work))
        try:
            run_git(["fetch", "-q", "origin", "main"], cwd=str(work), extra_env=env)
            run_git(["checkout", "-q", "-B", "main", "FETCH_HEAD"], cwd=str(work))
        except SetupError:
            pass  # empty repository: the first push creates main
        # Skip the large upload when the repository already holds the same SDK content.
        remote_archives = sorted(work.glob("*.zip"))
        if remote_archives and archives_equivalent(remote_archives[0], archive):
            info("  archive already up to date in the private repository")
            return
        # drop archives from earlier runs so the repository does not grow
        for old in remote_archives:
            old.unlink()
        shutil.copy2(archive, work / archive.name)
        (work / "README.md").write_text(
            "# FBX SDK (private)\n\n"
            f"This private repository holds a minimal archive of the Autodesk FBX SDK {version} "
            "(Windows x64) used by the release CI of the FBX2Spine project. It was created and is "
            "maintained by `scripts/setup_fbx_sdk_secret.py`.\n\n"
            "**The FBX SDK is proprietary Autodesk software. Keep this repository private.**\n",
            encoding="utf-8")
        run_git(["add", "-A"], cwd=str(work))
        if not run_git(["status", "--porcelain"], cwd=str(work)):
            info("  archive already up to date in the private repository")
            return
        run_git(["commit", "-q", "-m", f"FBX SDK {version} minimal archive"], cwd=str(work), extra_env=env)
        info("  pushing the archive (a few tens of MB) ...")
        for attempt in range(1, 4):
            try:
                run_git(["push", "-q", "origin", "main"], cwd=str(work), extra_env=env)
                break
            except SetupError as error:
                transient = any(marker in str(error).lower() for marker in
                                ("failed to connect", "timed out", "could not resolve",
                                 "connection reset", "network is unreachable"))
                if not transient or attempt == 3:
                    raise
                info(f"  network error while pushing, retrying ({attempt + 1}/3) ...")
                time.sleep(5 * attempt)


def install_deploy_key(gh, owner, name):
    """Creates a fresh read-only deploy key. Returns the private key text."""
    private_text, public_text = generate_openssh_ed25519_key(KEY_TITLE)
    for key in gh.call("GET", f"/repos/{owner}/{name}/keys?per_page=100"):
        if key["title"].startswith(KEY_TITLE):
            gh.call("DELETE", f"/repos/{owner}/{name}/keys/{key['id']}")
    gh.call("POST", f"/repos/{owner}/{name}/keys", {
        "title": f"{KEY_TITLE}-{int(time.time())}",
        "key": public_text,
        "read_only": True,
    }, expected=(201,))
    return private_text


def store_in_project(gh, owner, repo, ssh_url, deploy_private_key):
    public_key = gh.call("GET", f"/repos/{owner}/{repo}/actions/secrets/public-key")
    sealed = sealed_box_seal(deploy_private_key.encode(), base64.b64decode(public_key["key"]))
    gh.call("PUT", f"/repos/{owner}/{repo}/actions/secrets/{SECRET_NAME}", {
        "encrypted_value": base64.b64encode(sealed).decode(),
        "key_id": public_key["key_id"],
    }, expected=(201, 204))
    # Repository variables are created with POST and updated with PATCH (a secret takes PUT,
    # a variable does not). Ask first so re-runs update instead of failing.
    variable_path = f"/repos/{owner}/{repo}/actions/variables"
    exists = gh.call("GET", f"{variable_path}/{VARIABLE_NAME}", expected=(200, 404))
    if exists is not None and "value" in exists:
        gh.call("PATCH", f"{variable_path}/{VARIABLE_NAME}", {"value": ssh_url}, expected=(204,))
    else:
        gh.call("POST", variable_path, {"name": VARIABLE_NAME, "value": ssh_url}, expected=(201,))


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------

def main(argv=None):
    default_owner, default_repo = default_repo_from_origin()
    parser = argparse.ArgumentParser(
        description="Give the FBX2Spine release CI private access to the FBX SDK (one-time setup).",
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sdk-dir", help="FBX SDK install directory")
    parser.add_argument("--zip", help="existing full SDK zip to build the archive from")
    parser.add_argument("--owner", default=default_owner, help="GitHub owner of the FBX2Spine repository")
    parser.add_argument("--repo", default=default_repo, help="FBX2Spine repository name")
    parser.add_argument("--sdk-repo", default="fbx-sdk-private", help="name of the private SDK repository")
    parser.add_argument("--login", help="GitHub account whose stored login to use (default: --owner)")
    parser.add_argument("--token-env", help="environment variable holding a GitHub token")
    parser.add_argument("--skip-upload", action="store_true",
                        help="assume the private repository already holds the SDK archive and skip git push "
                             "(useful when github.com HTTPS is unreachable but the API works)")
    parser.add_argument("--dry-run", action="store_true", help="no network calls; build the archive only")
    args = parser.parse_args(argv)

    if not args.owner or not args.repo:
        parser.error("could not tell the GitHub repository from the `origin` remote; use --owner/--repo")
    owner, repo = args.owner, args.repo
    login = args.login or owner
    ssh_url = f"git@{GIT_SSH_HOST}:{owner}/{args.sdk_repo}.git"
    https_url = f"{GIT_URL_PREFIX}/{owner}/{args.sdk_repo}.git"

    # 1. minimal archive
    info("[1/4] Building the minimal FBX SDK archive ...")
    with tempfile.TemporaryDirectory(prefix="fbx2spine-sdk-zip-") as tmp:
        archive = Path(tmp) / "fbx-sdk.zip"
        if args.zip:
            if not os.path.isfile(args.zip):
                raise SetupError(f"{args.zip} does not exist.")
            sdk_dir = None
            info(f"  source zip : {args.zip}")
        else:
            sdk_dir = args.sdk_dir or find_sdk_dir()
            info(f"  SDK        : {sdk_dir}")
        total, missing, version = build_minimal_zip(sdk_dir, args.zip, archive)
        size = archive.stat().st_size
        if missing:
            raise SetupError("The SDK is missing files the build needs: " + ", ".join(missing)
                             + ". Use --sdk-dir to point at a complete FBX SDK 2020.x install.")
        info(f"  archive    : {size / 1048576:.1f} MiB compressed, {total / 1048576:.1f} MiB "
             f"uncompressed, SDK {version}")
        if size >= MAX_GITHUB_FILE_BYTES:
            raise SetupError("The archive is too large for a single GitHub file (100 MiB).")

        if args.dry_run:
            info("[2/4] would create the private repository " + f"{owner}/{args.sdk_repo} and push the archive")
            info("[3/4] would register a read-only deploy key on it")
            info("[4/4] would store secret " + SECRET_NAME + " and variable " + VARIABLE_NAME
                 + f" ({ssh_url}) in {owner}/{repo}")
            info("Dry run finished: nothing was sent to GitHub.")
            return 0

        # 2. private repository
        info("[2/4] Checking the GitHub login and the private SDK repository ...")
        token = read_token(login, args.token_env)
        gh = GitHub(token)
        user = gh.call("GET", "/user")
        if user["login"].lower() != owner.lower():
            account = gh.call("GET", f"/users/{owner}", expected=(200, 404))
            if not account or account.get("type") != "Organization":
                raise SetupError(
                    f"GitHub is logged in as '{user['login']}', but the target owner is '{owner}'. "
                    "This looks like the wrong account - nothing was changed.")
        info(f"  logged in  : {user['login']}")
        ensure_private_repo(gh, owner, args.sdk_repo)
        if args.skip_upload:
            info("  skipping the SDK upload (--skip-upload); using the archive already in the private repo")
        else:
            push_archive(token, user, https_url, archive, version)

        # 3. deploy key
        info("[3/4] Registering a read-only deploy key ...")
        deploy_private_key = install_deploy_key(gh, owner, args.sdk_repo)

        # 4. secret + variable in the FBX2Spine repository
        info(f"[4/4] Storing the secret {SECRET_NAME} and the variable {VARIABLE_NAME} in {owner}/{repo} ...")
        store_in_project(gh, owner, repo, ssh_url, deploy_private_key)

    info("")
    info("Done. CI can now fetch the FBX SDK privately. To publish a release:")
    info("  git push origin main")
    info("  git tag v3.1.0 && git push origin v3.1.0")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except SetupError as error:
        info("")
        info("ERROR: " + str(error))
        sys.exit(1)
    except zipfile.BadZipFile as error:
        info("")
        info(f"ERROR: not a valid zip file: {error}")
        sys.exit(1)
