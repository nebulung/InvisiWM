# TTY smoke test (fix list F1)

The first run of TrinityWM straight on a text terminal (TTY) rather than nested
inside another desktop. Run it at the laptop. Agreed with the user on 2026-12-25.

## Before you start

1. Build: `ninja -C ~/Projects/TrinityWM/build`, and make sure `foot` is installed.
2. Get SSH ready from another machine: run `ssh <you>@<laptop>` and check that it
   logs in. Leave that session open for the whole test.
3. Save anything that's open in the Cinnamon desktop.

## Start

1. Press Ctrl+Alt+F3 and log in.
2. Run:

       cd ~/Projects/TrinityWM
       ./build/trinitywm -s foot 2> ~/trinitywm-tty.log

On a TTY, Mod is Super. Mod+Return opens a terminal.

## Quit, and getting back if something goes wrong

Try these in order, and stop at the first one that works:

1. **Quit normally:** Mod+Shift+E. You should land back at the F3 prompt.
2. **Switch away:** Ctrl+Alt+F7 takes you back to Cinnamon. If it doesn't, try
   the other F-keys until you find your desktop.
3. **From SSH:** `pkill -x trinitywm`. If it's still running after five
   seconds, use `pkill -9 -x trinitywm`.
4. **Black screen after it quits (from SSH):** `sudo chvt 3`, or `sudo chvt 7`
   to get back to the desktop.
5. **Last resort (from SSH):** `sudo reboot`. If you have no SSH, hold the
   power button.

Afterwards, keep `~/trinitywm-tty.log` and copy any errors into the fix list.

## What to check

Switching terminals (fix list B1):

- [ ] Ctrl+Alt+F7 switches away to Cinnamon, and Ctrl+Alt+F3 brings back
      TrinityWM's picture, keyboard and mouse.
- [ ] No key or modifier is stuck after you come back, either in TrinityWM
      (Mod+Return opens one terminal) or in an app (typing in foot is normal).
- [ ] Switching still works while dragging a window, in the middle of a key
      chain, and with a frozen app focused (in foot, run `kill -STOP $$` from a
      second shell, then switch).

Keyboard (fix list B4). Edit `~/.config/trinitywm/trinitywm.conf`, or start
TrinityWM with `-c` to point it at a copy:

- [ ] `Layout = "us,de"` with `Options = "grp:alt_shift_toggle"`: Alt+Shift
      switches between the two layouts in foot.
- [ ] Turn Caps Lock and Num Lock on, change `Layout`, then run
      `./build/trinitywm-ctl action "Reconfigure"` from foot. Both stay on.

General:

- [ ] Monitor, mouse, frames and theme look the same as they do nested.
- [ ] Mod+Shift+E quits cleanly and the F3 prompt works afterwards.
