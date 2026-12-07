#!/usr/bin/env python3
"""Post a GitHub release, with its notes, to the Discord #releases channel.

Run by .github/workflows/discord-release.yml. The release comes from the event payload
(on: release) or, for a manual run, from the GitHub API by tag (RELEASE_TAG).
Env: DISCORD_WEBHOOK (the channel webhook URL), GITHUB_TOKEN, GITHUB_REPOSITORY,
GITHUB_EVENT_PATH; DRY_RUN=1 prints the messages instead of sending them.
"""
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

COLOR = 0xD63FB5  # the VIVR pink of the README badges
DESC_LIMIT = 4000  # Discord allows 4096 per embed description and 6000 per message: one embed per message


def http(url, data=None, headers=None):
    req = urllib.request.Request(url, data=data, headers={"User-Agent": "vivr-release-post", **(headers or {})})
    for _ in range(5):
        try:
            with urllib.request.urlopen(req) as r:
                body = r.read()
                return json.loads(body) if body else None
        except urllib.error.HTTPError as e:
            if e.code == 429:
                time.sleep(float(json.loads(e.read()).get("retry_after", 1)) + 0.2)
                continue
            sys.exit(f"{url.split('?')[0].rsplit('/', 1)[0]}... -> HTTP {e.code}: {e.read()[:300]!r}")
    sys.exit("rate limited too long")


def load_release():
    tag = os.environ.get("RELEASE_TAG")
    if tag:
        return http(
            f"https://api.github.com/repos/{os.environ['GITHUB_REPOSITORY']}/releases/tags/{tag}",
            headers={"Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json"},
        )
    with open(os.environ["GITHUB_EVENT_PATH"]) as f:
        return json.load(f)["release"]


def to_discord(md):
    """GitHub Markdown to what an embed shows: tables become lists, headings become bold lines."""
    out, lines, i = [], (md or "").replace("\r", "").split("\n"), 0
    while i < len(lines):
        line = lines[i]
        if line.startswith("|"):
            rows = []
            while i < len(lines) and lines[i].startswith("|"):
                cells = [c.strip() for c in lines[i].strip().strip("|").split("|")]
                if not all(re.fullmatch(r":?-+:?", c) for c in cells):
                    rows.append(cells)
                i += 1
            out += [f"- **{r[0]}**: " + " ".join(r[1:]) for r in rows[1:]]  # rows[0] is the header
            continue
        m = re.match(r"#{1,6}\s+(.*)", line)
        out.append(f"**{m.group(1)}**" if m else line)
        i += 1
    return re.sub(r"\n{3,}", "\n\n", "\n".join(out)).strip()


def split(text, limit=DESC_LIMIT):
    """Pieces of at most `limit` characters, cut before section titles, then between lines."""
    pieces = []
    for part in re.split(r"\n(?=\*\*[^*\n]+\*\*\n)", text):
        while len(part) > limit:
            cut = part.rfind("\n", 0, limit)
            cut = cut if cut > 0 else limit
            pieces.append(part[:cut])
            part = part[cut:].lstrip("\n")
        pieces.append(part)
    out = [""]
    for p in pieces:
        if out[-1] and len(out[-1]) + len(p) + 2 > limit:
            out.append(p)
        else:
            out[-1] = f"{out[-1]}\n\n{p}".strip()
    return out


def embeds(rel):
    links = " · ".join(f"[{a['name']}]({a['browser_download_url']})" for a in rel.get("assets", []))
    text = to_discord(rel.get("body"))
    if links:
        text = f"{text}\n\n**Download:** {links}".strip()
    pieces = split(text) if text else [""]
    out = []
    for k, piece in enumerate(pieces):
        e = {"color": COLOR}
        if piece:
            e["description"] = piece
        if k == 0:
            e["title"] = (rel.get("name") or rel["tag_name"])[:256]
            e["url"] = rel["html_url"]
            a = rel["author"]
            e["author"] = {"name": a["login"], "icon_url": a["avatar_url"], "url": a["html_url"]}
        if k == len(pieces) - 1:
            e["footer"] = {"text": rel["tag_name"]}
            e["timestamp"] = rel.get("published_at") or rel["created_at"]
        out.append(e)
    return out


def main():
    rel = load_release()
    if rel.get("draft"):
        print(f"{rel['tag_name']} is a draft: not posted")
        return
    for e in embeds(rel):
        msg = {"embeds": [e], "allowed_mentions": {"parse": []}}
        if os.environ.get("DRY_RUN") == "1":
            print(json.dumps(msg, ensure_ascii=False, indent=1))
            continue
        sent = http(
            os.environ["DISCORD_WEBHOOK"] + "?wait=true",
            data=json.dumps(msg).encode(),
            headers={"Content-Type": "application/json"},
        )
        print(f"{rel['tag_name']}: posted message {sent['id']}")
        time.sleep(1)


if __name__ == "__main__":
    main()
