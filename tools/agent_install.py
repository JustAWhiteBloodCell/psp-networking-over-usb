#!/usr/bin/env python3
"""agent-install: put the dev agent on the PSP memory stick (DOC-66 phase 4, AGT-01).

With the card in the host reader (mounted, for example, at /media/user/disk):
  agent_install.py                      install: copy the files, add the plugin lines
  agent_install.py --dry-run            print what it would do
  agent_install.py --uninstall          remove the plugin lines (the files stay)

It copies:
  build/psp/pnou_agent.prx        -> <card>/seplugins/psp-nou/pnou_agent.prx
  build/psp/PNOURUN/EBOOT.PBP     -> <card>/PSP/GAME/PNOURUN/EBOOT.PBP   (the runner, AGT-40)
and adds the agent to the plugin list of the CFW:
  PRO:   seplugins/vsh.txt and seplugins/game.txt: "ms0:/seplugins/psp-nou/pnou_agent.prx 1"
  ARK-4: seplugins/PLUGINS.TXT: "vsh, ms0:/..., on" and "game, ms0:/..., on"
--cfw auto (default) takes ARK-4 if PLUGINS.TXT exists, else PRO.

Before it changes a plugin file the first time, it keeps a copy as <file>.pnou-bak. Other lines
stay as they are, with their line ends. Running it again changes nothing.

Caution: a plugin starts at each boot. To keep the agent out once, hold L at power-on (AGT-03).
To disable all plugins on PRO, hold R at power-on for the recovery menu.
"""
import argparse
import os
import shutil
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEFAULT_CARD = "/media/user/disk"
AGENT_NAME = "pnou_agent.prx"
PSP_PATH = "ms0:/seplugins/psp-nou/" + AGENT_NAME


class Fail(Exception):
    pass


def ci_join(base, *parts):
    """base/parts, with each part matched to an existing entry with no regard to case (FAT)."""
    path = base
    for part in parts:
        match = part
        if os.path.isdir(path):
            for e in os.listdir(path):
                if e.lower() == part.lower():
                    match = e
                    break
        path = os.path.join(path, match)
    return path


def read_lines(path):
    """The lines with their ends, and the line end to use for new lines."""
    if not os.path.exists(path):
        return [], "\n"
    with open(path, "rb") as f:
        data = f.read().decode("latin-1")
    lines = data.splitlines(keepends=True)
    eol = "\r\n" if "\r\n" in data else "\n"
    if lines and not lines[-1].endswith(("\n", "\r")):
        lines[-1] += eol
    return lines, eol


def is_agent_line(line):
    return AGENT_NAME in line.lower()


def edit_plugin_file(path, wanted, dry_run, actions):
    """Replaces the agent lines in path by wanted (a list of lines with no end). [] removes them."""
    lines, eol = read_lines(path)
    kept = [l for l in lines if not is_agent_line(l)]
    new = kept + [w + eol for w in wanted]
    if new == lines:
        actions.append("unchanged %s" % path)
        return
    actions.append("%s %s: %s" % ("would write" if dry_run else "write", path,
                                  ", ".join(wanted) if wanted else "agent lines removed"))
    if dry_run:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    backup = path + ".pnou-bak"
    if os.path.exists(path) and not os.path.exists(backup):
        shutil.copy2(path, backup)
    with open(path, "wb") as f:
        f.write("".join(new).encode("latin-1"))


def copy_file(src, dst, dry_run, actions):
    if not os.path.exists(src):
        raise Fail("%s is missing: run make -C psp stage" % src)
    if os.path.exists(dst):
        with open(src, "rb") as a, open(dst, "rb") as b:
            if a.read() == b.read():
                actions.append("unchanged %s" % dst)
                return
    actions.append("%s %s" % ("would copy" if dry_run else "copy", dst))
    if not dry_run:
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)


def detect_cfw(card):
    return "ark" if os.path.exists(ci_join(card, "seplugins", "PLUGINS.TXT")) else "pro"


def run(card, build, cfw="auto", uninstall=False, dry_run=False, game=True):
    """Returns the list of actions."""
    if not os.path.isdir(ci_join(card, "PSP")):
        raise Fail("%s has no PSP folder: is the memory stick mounted there?" % card)
    if cfw == "auto":
        cfw = detect_cfw(card)
    actions = ["CFW plugin format: %s" % cfw.upper()]
    if not uninstall:
        copy_file(os.path.join(build, "psp", AGENT_NAME), ci_join(card, "seplugins", "psp-nou", AGENT_NAME), dry_run, actions)
        copy_file(os.path.join(build, "psp", "PNOURUN", "EBOOT.PBP"), ci_join(card, "PSP", "GAME", "PNOURUN", "EBOOT.PBP"),
                  dry_run, actions)
    if cfw == "pro":
        edit_plugin_file(ci_join(card, "seplugins", "vsh.txt"), [] if uninstall else [PSP_PATH + " 1"], dry_run, actions)
        edit_plugin_file(ci_join(card, "seplugins", "game.txt"), [] if uninstall or not game else [PSP_PATH + " 1"],
                         dry_run, actions)
    else:
        wanted = [] if uninstall else ["vsh, %s, on" % PSP_PATH] + (["game, %s, on" % PSP_PATH] if game else [])
        edit_plugin_file(ci_join(card, "seplugins", "PLUGINS.TXT"), wanted, dry_run, actions)
    if not dry_run:
        os.sync()
    return actions


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--card", default=DEFAULT_CARD, help="the mounted memory stick (default %(default)s)")
    ap.add_argument("--build", default=os.path.join(ROOT, "build"), help="the staged build (make -C psp stage)")
    ap.add_argument("--cfw", choices=["auto", "pro", "ark"], default="auto")
    ap.add_argument("--uninstall", action="store_true", help="remove the plugin lines")
    ap.add_argument("--no-game", action="store_true", help="XMB only: no game.txt line (then no runner mode)")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    try:
        for line in run(a.card, a.build, a.cfw, a.uninstall, a.dry_run, not a.no_game):
            print(line)
    except Fail as e:
        print("agent-install: %s" % e, file=sys.stderr)
        return 1
    if not a.dry_run and not a.uninstall:
        print("Done. Unmount the card (udisksctl unmount -b <device>), put it in the PSP, and restart the PSP.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
