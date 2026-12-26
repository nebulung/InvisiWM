# TTY smoke test (fix list F1)

The first run of TrinityWM straight on a text terminal (TTY), not inside
another desktop. You run it at the laptop. The steps were agreed with the user
on 2026-12-25 and rewritten in more detail on 2026-12-26 because the laptop is
slow.

The test is split into three short rounds. Each round is one run of TrinityWM.
Do them on different days if you like. Every round **quits by itself after 10
minutes**, so even if the screen freezes, waiting brings you back to the text
prompt. For a longer or shorter limit, put `MINUTES=15` (or another number) in
front of the command.

## Tips for a slow laptop

- Wait. Starting TrinityWM, opening foot and switching terminals can each take
  10 to 30 seconds. Before deciding something is broken, count to 30.
- Press each key combination once, firmly, then wait. Pressing again while it is
  still busy queues up extra presses.
- Close Firefox and other big apps in Cinnamon before you start.
- Keep this page open on your phone or on paper. You can't see it while
  TrinityWM is on the screen.
- Write down what you see as you go. Afterwards, tell me the round number, the
  step and what happened.

## Keys you'll need

| Keys | What it does |
| --- | --- |
| Ctrl+Alt+F3 | go to text terminal 3, where the test runs |
| Ctrl+Alt+F7 | go back to Cinnamon (it runs on terminal 7) |
| Super+Return | open a foot terminal inside TrinityWM |
| Super+Shift+E | quit TrinityWM |
| Super+Q | close the focused window |

Super is the Windows key. On a TTY, TrinityWM's "Mod" is Super.

## Before the first round (in Cinnamon)

1. Open a terminal and build:

       cd ~/Projects/TrinityWM
       ninja -C build

   Wait for it to finish. It should end without errors.
2. Save anything open in Cinnamon. A reboot is the last-resort fix.
3. Optional: if you have a second computer or a phone with an SSH app, that
   gives you an extra way out. SSH isn't installed on this laptop yet. Install
   it with `sudo apt install openssh-server`, then from the other device run
   `ssh nebulung@<the laptop's address>` and check that it logs in. You can skip
   this step, because the 10-minute limit is the main safety net.

## Starting a round (the same each time)

1. Press **Ctrl+Alt+F3**. The screen turns into a black text screen with a
   login prompt. This may take a few seconds.
2. Type your user name, press Enter, then type your password and press Enter.
   Nothing shows while you type the password. That's normal.
3. Type the following, then press Enter (put the round number in place of `1`):

       cd ~/Projects/TrinityWM && tests/tty/run.sh 1

4. It prints `Round 1. Quits by itself after 10 minutes.`, and after a moment
   the screen switches to TrinityWM with a foot terminal open. Allow up to 30
   seconds.
5. When the round ends, you are back at the text prompt with a line saying how
   it ended. **Write that line down.**
6. To go back to Cinnamon, press **Ctrl+Alt+F7**. To log out of the text
   terminal first, type `exit`.

## If something goes wrong

Try these in order and stop at the first one that works:

1. **Super+Shift+E** to quit TrinityWM.
2. **Wait** until the 10-minute limit runs out. You'll be back at the text
   prompt.
3. **Ctrl+Alt+F7** to get back to Cinnamon.
4. If you set up SSH: from the other device, run `pkill -x trinitywm`. If you
   still see the TrinityWM screen after 30 seconds, run `sudo chvt 7`.
5. Last resort: hold the power button until the laptop turns off, then start it
   again.

Whatever happens, the log is kept in `~/trinitywm-tty/round1.log` (with that
round's number in place of `1`). Tell me about it, and I'll read it.

## Round 1: does it work at all, and does switching away work?

Start with `tests/tty/run.sh 1`.

1. [ ] TrinityWM appears, with a foot window that has a frame and a title bar.
      The mouse pointer moves.
2. [ ] Click into foot and type `echo hello`, then Enter. The letters appear as
      you type and `hello` is printed.
3. [ ] Press **Super+Return**. A second foot window opens.
4. [ ] Drag a window by its title bar. It moves.
5. [ ] Press **Ctrl+Alt+F7**. Cinnamon comes back. Wait until it responds to
      the mouse.
6. [ ] Press **Ctrl+Alt+F3**. TrinityWM's picture comes back, with both
      windows. The mouse moves again.
7. [ ] Type `echo back` in foot. Every letter appears once. No letter repeats
      on its own, and nothing acts as if Ctrl or Alt were still held down.
8. [ ] Press **Super+Return** once. Exactly one new window opens.
9. [ ] Press **Super+Shift+E**. You're back at the text prompt, and it says
      `TrinityWM quit normally.`
10. [ ] Type `ls` and press Enter. The text prompt still works.

If step 5 or 6 fails, stop here and wait for the 10-minute limit.

## Round 2: switching away while busy

Start with `tests/tty/run.sh 2`. This round adds a key chain: Ctrl+X, then B.

1. [ ] **During a drag:** hold the left mouse button on a title bar and move a
      little. While still holding the button, press **Ctrl+Alt+F7**. Let go of
      the mouse in Cinnamon. Then press **Ctrl+Alt+F3**. The window isn't
      stuck to the pointer, and clicking works normally.
2. [ ] **In a key chain:** press **Ctrl+X** and let go (the start of the
      chain), then at once press **Ctrl+Alt+F7**. Cinnamon comes back: the
      chain didn't block the switch. Come back with **Ctrl+Alt+F3** and type
      `abc` in foot. `abc` appears. (A chain gives up after 3 seconds, so by
      now it's over and doesn't take the keys.)
3. [ ] **With a frozen app:** press **Super+Return** for a second foot. In the
      first foot, type `kill -STOP $PPID` and press Enter. That foot freezes on
      purpose. Click the frozen window so it has focus, then press
      **Ctrl+Alt+F7**, and come back with **Ctrl+Alt+F3**. The switch works
      both ways. In the second foot, type `pkill -CONT foot` to unfreeze it.
4. [ ] Press **Super+Shift+E**. It quits normally.

## Round 3: keyboard layouts

Start with `tests/tty/run.sh 3`. This round uses two layouts, US and German,
and **Alt+Shift** switches between them. On a German layout, the Y and Z keys
swap places, which makes it easy to tell which layout is active.

1. [ ] In foot, press the **Y** key. It types `y`.
2. [ ] Press **Alt+Shift**, then the **Y** key. It types `z` (German).
3. [ ] Press **Alt+Shift** again, then **Y**. It types `y` again.
4. [ ] In foot, type `tests/tty/run.sh de` but don't press Enter yet.
5. [ ] Turn on **Caps Lock** and **Num Lock**. Their lights come on, if the
      laptop has lights for them. Now press Enter. It prints
      `Reloaded, Layout = de`.
6. [ ] Caps Lock and Num Lock are still on: typed letters come out as
      capitals, and the number pad types numbers.
7. [ ] Turn Caps Lock off, then run `tests/tty/run.sh us` to switch back. It
      prints `Reloaded, Layout = us,de`. (On the German layout, `/` is
      Shift+7, `-` is the key right of `.`, and `y` is on the Z key.)
8. [ ] Press **Super+Shift+E**. It quits normally.

## Also note, in any round

- [ ] The screen fills the whole monitor, at the right size and not blurry.
- [ ] Frames, title bars and colours look the same as when TrinityWM runs
      nested in Cinnamon.

## When you're done

Tell me which steps failed, and what you saw. I'll read the logs in
`~/trinitywm-tty/` and add each failure to `docs/fix-list.md`. F1 is marked
done once all three rounds pass.
