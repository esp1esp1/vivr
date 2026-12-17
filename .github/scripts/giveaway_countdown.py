#!/usr/bin/env python3
"""Keep the Discord #giveaway message's subscriber countdown up to date.

Run by .github/workflows/giveaway-countdown.yml. Reads the YouTube channel's public subscriber count
and edits the giveaway message through the webhook that posted it (a webhook can edit only its own
messages). Once the count reaches the goal, the message says entries are closed; the draw itself is
done by hand (a bot lists the 🎉 reactions), not here.

YouTube shows counts of 1,000 and up abbreviated to three digits (1.23K), so above 1,000 the
countdown is approximate; the abbreviation never reaches 2K before 2,000 is reached.

Env:
  YOUTUBE_CHANNEL_ID         the channel (UC...)
  GIVEAWAY_GOAL              subscriber goal, e.g. 2000
  DISCORD_GIVEAWAY_WEBHOOK   webhook URL of #giveaway (the one that posted the message)
  GIVEAWAY_MESSAGE_ID        the giveaway message
  GIVEAWAY_RULES_URL         link to the pinned official rules message (optional)
  DRY_RUN=1                  print the message instead of editing it
  SUBSCRIBERS                use this count instead of reading YouTube (tests)
"""
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

ENTRY = "🎉"


def http(url, data=None, method=None, headers=None):
    req = urllib.request.Request(url, data=data, method=method,
                                 headers={"User-Agent": "Mozilla/5.0 (vivr-giveaway)", **(headers or {})})
    with urllib.request.urlopen(req, timeout=20) as r:
        return r.read()


def subscribers(channel_id):
    """The public count as YouTube shows it, as a number, and whether it is abbreviated."""
    page = http(f"https://www.youtube.com/channel/{channel_id}/about",
                headers={"Accept-Language": "en-US", "Cookie": "CONSENT=YES+1"}).decode()
    m = re.search(r'"subscriberCountText":(?:"([^"]+)"|\{"simpleText":"([^"]+)")', page)
    if not m:
        raise ValueError("no subscriber count on the channel page (hidden, or the page layout changed)")
    return parse(m.group(1) or m.group(2))


def parse(text):
    m = re.match(r"([\d.,]+)\s*([KM]?)", text.strip())
    if not m:
        raise ValueError(f"unreadable subscriber count {text!r}")
    value, unit = float(m.group(1).replace(",", "")), m.group(2)
    return round(value * {"": 1, "K": 1_000, "M": 1_000_000}[unit]), bool(unit)


def render(count, rounded, goal, rules_url):
    left = max(goal - count, 0)
    pct = min(count * 100 // goal, 100)  # rounded down: never 100% before the goal
    bar = "▓" * (pct // 10) + "░" * (10 - pct // 10)
    approx = "≈ " if rounded else ""
    head = (
        f"# 🎮 VIVR {goal:,} subscriber giveaway\n"
        "**Prize:** one GTA VI limited edition DualSense controller\n"
        "**Who can enter:** 21 and older, US residents only. Free: nothing to buy, and you don't need to subscribe.\n"
    )
    if left:
        status = (
            f"**How to enter:** react {ENTRY} to this message. One entry per person.\n"
            f"**Draw:** when FPV Ryan reaches {goal:,} YouTube subscribers, one winner is picked at random "
            f"from the {ENTRY} reactions.\n\n"
            f"🎯 **{approx}{count:,} / {goal:,} subscribers · {approx}{left:,} to go**\n"
            f"`{bar}` {pct}%"
        )
    else:
        status = (
            f"**Entries are closed.** The winner is drawn at random from the {ENTRY} reactions and announced "
            f"here.\n\n🏁 **{goal:,} subscribers reached!**\n`{bar}` 100%"
        )
    foot = f"\n-# Checked <t:{int(time.time())}:R>" + (f" · [Official rules]({rules_url})" if rules_url else "")
    if rounded and left:
        foot += " · YouTube rounds counts above 1,000"
    return head + status + foot


def main():
    env = os.environ
    goal = int(env["GIVEAWAY_GOAL"])
    try:
        count, rounded = parse(env["SUBSCRIBERS"]) if env.get("SUBSCRIBERS") else subscribers(env["YOUTUBE_CHANNEL_ID"])
    except (urllib.error.URLError, ValueError, TimeoutError) as e:
        print(f"::warning::subscriber count not read this time: {e}")  # the next run tries again
        return
    content = render(count, rounded, goal, env.get("GIVEAWAY_RULES_URL"))
    print(f"{count:,} subscribers{' (rounded)' if rounded else ''}, goal {goal:,}")
    if env.get("DRY_RUN") == "1":
        print(content)
        return
    url = f"{env['DISCORD_GIVEAWAY_WEBHOOK']}/messages/{env['GIVEAWAY_MESSAGE_ID']}"
    current = json.loads(http(url))["content"]
    if "Entries are closed" in current:
        print("goal already reached: message left as it is")
        return
    try:
        http(url, data=json.dumps({"content": content, "allowed_mentions": {"parse": []}}).encode(), method="PATCH",
             headers={"Content-Type": "application/json"})
    except urllib.error.HTTPError as e:
        sys.exit(f"edit failed: HTTP {e.code} {e.read()[:300]!r}")
    print("message updated" + (" (goal reached: entries closed)" if count >= goal else ""))


if __name__ == "__main__":
    main()
