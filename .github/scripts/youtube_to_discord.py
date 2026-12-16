#!/usr/bin/env python3
"""Post new videos from a YouTube channel to Discord: #videos (with a role ping) and #general.

Run by .github/workflows/youtube-discord.yml every 15 minutes. It reads the channel's public feed
(the newest 15 videos), posts each video it has not seen before whose title or description matches
YOUTUBE_MATCH, and remembers what it saw in STATE_FILE (kept between runs in the Actions cache).
With no state yet (first run, or the cache was evicted) it records the feed and posts nothing,
so a lost cache never reposts old videos.

Env:
  YOUTUBE_CHANNEL_ID       the channel (UC...)
  YOUTUBE_MATCH            regex a video's title or description must match (empty = every video)
  DISCORD_VIDEOS_WEBHOOK   webhook of #videos (gets the ping)
  DISCORD_GENERAL_WEBHOOK  webhook of #general (optional; no ping)
  VIDEO_PING_ROLE_ID       role to ping in #videos (optional)
  STATE_FILE               where the seen video IDs are kept (default .yt-state/seen.json)
  POST_LATEST              post the N newest matching videos again, seen or not (manual runs)
  DRY_RUN=1                print what would be posted, send nothing, keep the state file as it was
"""
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET

NS = {"a": "http://www.w3.org/2005/Atom", "yt": "http://www.youtube.com/xml/schemas/2015",
      "media": "http://search.yahoo.com/mrss/"}
MAX_PER_RUN = 5  # a burst bigger than this is a state problem, not a real upload spree
KEEP_IDS = 300


def http(url, data=None, headers=None, timeout=20):
    req = urllib.request.Request(url, data=data, headers={"User-Agent": "vivr-youtube-post", **(headers or {})})
    for _ in range(5):
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            if e.code == 429 and data is not None:
                time.sleep(float(json.loads(e.read()).get("retry_after", 1)) + 0.2)
                continue
            raise
    raise RuntimeError("rate limited too long")


def feed(channel_id):
    root = ET.fromstring(http(f"https://www.youtube.com/feeds/videos.xml?channel_id={channel_id}"))
    author = root.findtext("a:title", "", NS)
    videos = []
    for e in root.findall("a:entry", NS):
        videos.append({
            "id": e.findtext("yt:videoId", "", NS),
            "title": e.findtext("a:title", "", NS),
            "published": e.findtext("a:published", "", NS),
            "description": e.findtext("media:group/media:description", "", NS),
        })
    return author, sorted(videos, key=lambda v: v["published"])  # oldest first


def send(webhook, content, ping_role=None):
    msg = {"content": content, "allowed_mentions": {"parse": [], "roles": [ping_role] if ping_role else []}}
    body = http(webhook + "?wait=true", data=json.dumps(msg).encode(), headers={"Content-Type": "application/json"})
    return json.loads(body)["id"]


def main():
    env = os.environ
    state_file = env.get("STATE_FILE", ".yt-state/seen.json")
    dry = env.get("DRY_RUN") == "1"
    repost = int(env.get("POST_LATEST") or 0)
    match = re.compile(env.get("YOUTUBE_MATCH", ""))
    role = env.get("VIDEO_PING_ROLE_ID") or None

    try:
        author, videos = feed(env["YOUTUBE_CHANNEL_ID"])
    except (urllib.error.URLError, ET.ParseError, TimeoutError) as e:
        # YouTube's feed fails now and then; the next run tries again with the same state.
        print(f"::warning::YouTube feed not read this time: {e}")
        return

    seen = None
    if os.path.exists(state_file):
        with open(state_file) as f:
            seen = json.load(f)["seen"]
    wanted = [v for v in videos if match.search(v["title"]) or match.search(v["description"])]

    if repost:
        todo = wanted[-repost:]
    elif seen is None:
        todo = []
        print(f"no saved state: {len(videos)} videos in the feed recorded, none posted")
    else:
        todo = [v for v in wanted if v["id"] not in seen]
        if len(todo) > MAX_PER_RUN:
            print(f"::warning::{len(todo)} unseen videos at once; posting only the newest {MAX_PER_RUN}")
            todo = todo[-MAX_PER_RUN:]

    new_seen = list(seen or [])
    posted = []
    failed = None
    for v in todo:
        url = f"https://www.youtube.com/watch?v={v['id']}"
        ping = f"<@&{role}> " if role else ""
        lines = (f"{ping}New video from {author}!\n{url}", f"📺 New video from {author}!\n{url}")
        if dry:
            print(f"would post {v['id']} ({v['title']}): {lines}")
            continue
        try:
            mid = send(env["DISCORD_VIDEOS_WEBHOOK"], lines[0], role)
        except urllib.error.URLError as e:
            detail = f"HTTP {e.code} {e.read()[:300]!r}" if isinstance(e, urllib.error.HTTPError) else str(e)
            failed = f"#videos post of {v['id']} failed: {detail}"  # retried next run: not marked seen
            break
        print(f"{v['id']} ({v['title']}): posted to #videos as {mid}")
        posted.append(v["id"])
        if env.get("DISCORD_GENERAL_WEBHOOK"):
            try:  # #videos has it already: a failure here is reported, not retried (it would repost #videos)
                print(f"{v['id']}: posted to #general as {send(env['DISCORD_GENERAL_WEBHOOK'], lines[1])}")
            except urllib.error.URLError as e:
                print(f"::warning::#general post of {v['id']} failed: {e}")
        time.sleep(1)

    # Every video now in the feed counts as seen: the posted ones, and the ones the filter skipped.
    for v in videos:
        if v["id"] not in new_seen and (seen is None or v["id"] in posted or v not in todo):
            new_seen.append(v["id"])
    new_seen = new_seen[-KEEP_IDS:]
    changed = new_seen != (seen or [])
    if changed and not dry:
        os.makedirs(os.path.dirname(state_file) or ".", exist_ok=True)
        with open(state_file, "w") as f:
            json.dump({"seen": new_seen}, f)
    if env.get("GITHUB_OUTPUT"):
        with open(env["GITHUB_OUTPUT"], "a") as f:
            f.write(f"changed={'true' if changed and not dry else 'false'}\n")
    if failed:
        sys.exit(failed)


if __name__ == "__main__":
    main()
