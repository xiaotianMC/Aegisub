#!/usr/bin/env python3
# SPDX-License-Identifier: ISC
"""Checks the workbench's account assumptions with your own accounts, printing only cookie names and verdicts.

Run it yourself after signing in to the sites in a browser. Nothing is sent anywhere but to the sites' own
sign-in check addresses, and no cookie value is ever printed or written outside a private temporary folder that
is removed before the script ends.

  python3 tools/workbench-account-check.py cookie-file SITE COOKIES.txt
      Reads a Netscape cookie file you exported for the site (bilibili, youtube or niconico).
  python3 tools/workbench-account-check.py browser SITE BROWSER PROFILE_FOLDER [--yt-dlp PATH]
      Has yt-dlp read the browser profile without any address, as the workbench does, then checks the export.

For each it prints: whether yt-dlp wrote the export without an address (browser only), how many cookies the
export held, which cookie names of the site were present, whether the site's expected sign-in cookies were
among them, and what the site's sign-in check answered. Paste that output back; it holds no secret.
"""
import argparse
import http.client
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.parse

SITES = {
    "bilibili": {"domains": ["bilibili.com"], "login": ["SESSDATA", "DedeUserID"],
                 "check": "https://api.bilibili.com/x/web-interface/nav", "headers": {}},
    "youtube": {"domains": ["youtube.com"], "login": ["SAPISID", "__Secure-3PAPISID", "LOGIN_INFO"],
                "check": "https://www.youtube.com/account", "headers": {}},
    "niconico": {"domains": ["nicovideo.jp"], "login": ["user_session"],
                 "check": "https://nvapi.nicovideo.jp/v1/users/me",
                 "headers": {"X-Frontend-Id": "6", "X-Frontend-Version": "0"}},
}


def parse(text):
    cookies = []
    for line in text.splitlines():
        http_only = line.startswith("#HttpOnly_")
        if http_only:
            line = line[len("#HttpOnly_"):]
        elif not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 7:
            continue
        domain, sub, path, secure, expires, name, value = fields
        cookies.append({"domain": domain, "path": path, "secure": secure == "TRUE", "name": name, "value": value})
    return cookies


def allowed(domain, site):
    domain = domain.lstrip(".").lower()
    return any(domain == d or domain.endswith("." + d) for d in SITES[site]["domains"])


def check(site, cookies):
    url = urllib.parse.urlsplit(SITES[site]["check"])
    host = url.hostname
    header = "; ".join(f'{c["name"]}={c["value"]}' for c in cookies
                       if (host == c["domain"].lstrip(".") or host.endswith("." + c["domain"].lstrip(".")))
                       and url.path.startswith(c["path"] or "/"))
    if not header:
        return "no cookies for the check address: signed out"
    connection = http.client.HTTPSConnection(host, timeout=30)
    headers = dict(SITES[site]["headers"])
    headers["Cookie"] = header
    headers["User-Agent"] = "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0"
    try:
        connection.request("GET", url.path + ("?" + url.query if url.query else ""), headers=headers)
        response = connection.getresponse()
        body = response.read(2 * 1024 * 1024).decode("utf-8", "replace")
        location = response.getheader("Location") or ""
    except OSError as e:
        return f"no answer ({type(e).__name__})"
    finally:
        connection.close()
    status = response.status
    if site == "bilibili":
        if '"isLogin":true' in body:
            return f"HTTP {status}: signed in"
        if '"isLogin":false' in body:
            return f"HTTP {status}: signed out"
    elif site == "youtube":
        if 300 <= status < 400:
            return f"HTTP {status}: redirect to {'Google sign-in (signed out)' if 'accounts.google.com' in location else urllib.parse.urlsplit(location).netloc}"
        if '"LOGGED_IN":true' in body:
            return f"HTTP {status}: signed in"
        if '"LOGGED_IN":false' in body:
            return f"HTTP {status}: signed out"
    elif site == "niconico":
        if status == 200 and '"status":200' in body and '"user"' in body:
            return f"HTTP {status}: signed in"
        if status == 401:
            return f"HTTP {status}: signed out"
    return f"HTTP {status}: neither signed in nor signed out could be read (the workbench treats this as unknown)"


def report(site, text, label):
    cookies = parse(text)
    print(f"{label}: {len(cookies)} cookies in the export")
    kept = [c for c in cookies if allowed(c["domain"], site)]
    names = sorted({c["name"] for c in kept})
    print(f"  kept for {site}: {len(kept)} cookies, names: {', '.join(names) if names else '(none)'}")
    other = sorted({c["domain"].lstrip(".") for c in cookies if not allowed(c["domain"], site)})
    print(f"  dropped: {len(cookies) - len(kept)} cookies of {len(other)} other domains")
    expected = SITES[site]["login"]
    found = [n for n in expected if n in names]
    print(f"  expected sign-in cookies {', '.join(expected)}: {'found ' + ', '.join(found) if found else 'NONE FOUND'}")
    print(f"  sign-in check {SITES[site]['check']}: {check(site, kept)}")
    for c in cookies:
        c["value"] = ""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="mode", required=True)
    f = sub.add_parser("cookie-file")
    f.add_argument("site", choices=SITES)
    f.add_argument("file")
    b = sub.add_parser("browser")
    b.add_argument("site", choices=SITES)
    b.add_argument("browser", choices=["firefox", "chrome", "edge"])
    b.add_argument("profile")
    b.add_argument("--yt-dlp", default=shutil.which("yt-dlp") or "yt-dlp")
    args = parser.parse_args()

    if args.mode == "cookie-file":
        with open(args.file, encoding="utf-8-sig", errors="replace") as handle:
            report(args.site, handle.read(), "cookie file")
        return

    folder = tempfile.mkdtemp(prefix="aeg-account-check-")
    os.chmod(folder, 0o700)
    try:
        export = os.path.join(folder, "cookies.txt")
        env = {k: v for k, v in os.environ.items() if not k.lower().endswith("proxy")}
        env.update({"TMPDIR": folder, "TEMP": folder, "TMP": folder,
                    "http_proxy": "http://127.0.0.1:9", "https_proxy": "http://127.0.0.1:9", "all_proxy": "http://127.0.0.1:9"})
        version = subprocess.run([args.yt_dlp, "--version"], capture_output=True, text=True).stdout.strip()
        print(f"yt-dlp {version}")
        run = subprocess.run([args.yt_dlp, "--ignore-config", "--no-plugin-dirs", "--no-cache-dir",
                              "--cookies-from-browser", f"{args.browser}:{os.path.abspath(args.profile)}", "--cookies", export],
                             cwd=folder, env=env, capture_output=True, text=True, timeout=120)
        print(f"run without an address: exit code {run.returncode}")
        for line in run.stderr.splitlines():
            if line.startswith(("ERROR:", "Extracted ", "WARNING:")) or "cookies from" in line:
                print("  yt-dlp said: " + line)
        if not os.path.isfile(export):
            print("  NO EXPORT FILE: yt-dlp did not save the cookies without an address")
            return
        with open(export, encoding="utf-8", errors="replace") as handle:
            text = handle.read()
        os.remove(export)
        report(args.site, text, "browser export")
        text = ""
        left = os.listdir(folder)
        print(f"  other files yt-dlp left in its temporary folder: {len(left)}")
    finally:
        shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
