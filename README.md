# 🖱️ Mouse Jiggler — a tiny Bluetooth mouse that never lets your computer sleep

![made with](https://img.shields.io/badge/made%20with-ESP32-orange) ![bluetooth](https://img.shields.io/badge/Bluetooth-BLE%20mouse-blue) ![beginner friendly](https://img.shields.io/badge/beginner-friendly-brightgreen)

## What is this?

Imagine you have a computer at work or school. After a few minutes of not
touching the mouse, the screen goes dark or locks itself. That's called
**sleep** or **idle** — the computer is trying to save power.

This project is a **little box with a Bluetooth mouse inside it**. The box is a
small computer called an **ESP32** (about the size of a stamp). Every little
while, the box *pretends someone moved the mouse* — it wiggles the cursor in a
tiny circle. Because the computer thinks a real person is using it, **it never
goes to sleep**.

That's the whole idea. People call this a **"mouse jiggler."** Some folks use
one to keep their work computer awake while they're away, or to keep a meeting
from showing them as "idle."

> **Friendly note:** only use this on computers you are allowed to use. Don't
> use it to trick an employer or school in a way that breaks their rules. It's
> a fun electronics project — be a good human with it. 🙂

---

## What do you need? (shopping list)

| Thing | What it is | Notes |
|-------|-----------|-------|
| **ESP32 board** | The little brain + Bluetooth radio | Any common "ESP32 dev board" works (like ESP32-WROOM-32 / DOIT / NodeMCU-32S) |
| **USB cable** | To plug the board into a computer and give it power | Must be a **data** cable, not a "charge-only" cable |
| **A computer** | To load the program onto the board | Windows, Mac, or Linux |
| **A free program called PlatformIO** | The tool that builds and uploads the program | Installs into VS Code, or use the command line |

That's it. No soldering, no wiring, no extra chips. 🎉

---

## How it works (the easy version)

```
  ┌──────────────┐     Bluetooth      ┌─────────────────────────┐
  │   ESP32 box   │ ─── "mouse" ─────▶ │  Your computer (Windows, │
  │  (the jiggler)│     signal         │  Mac, or Linux)          │
  └──────────────┘                    └─────────────────────────┘
        │                                        ▲
        │  every 90 seconds it sends:            │
        │  "move the mouse a tiny bit"           │
        ▼                                        │
   the cursor wiggles in a small circle,        the computer sees a real
   then comes back to where it started          mouse and stays awake
```

1. The ESP32 introduces itself to your computer as a **Bluetooth mouse** named
   **"MX Master 3"** (that's just a name we made up — it can be anything).
2. Your computer pairs with it, exactly like pairing a real wireless mouse.
3. Every **90 seconds** the ESP32 sends a tiny "move the mouse" message.
4. The cursor draws a **small circle** and returns to the start, so it doesn't
   drift across your screen.
5. Because the computer sees movement, it **stays awake**.

The cool part: the box can be paired with **up to 4 computers at the same
time**, and it wiggles the mouse for *all of them* at once.

---

## Part 1 — Setting up your computer (do this once)

You need a tool called **PlatformIO**. It's the program that turns the code in
this folder into something the ESP32 understands, and then sends it over USB.

### Option A: PlatformIO inside VS Code (easiest)

1. Download and install **Visual Studio Code** from <https://code.visualstudio.com>
2. Open VS Code. On the left, click the **squares icon** (Extensions).
3. Search for **"PlatformIO IDE"** and click **Install**.
4. Wait for it to finish (it may take a few minutes the first time).

### Option B: PlatformIO on the command line

If you like terminals, open a terminal and type:

```bash
pip install platformio
```

(You need Python installed. On Windows you can get Python from
<https://python.org> — tick "Add Python to PATH" when installing.)

---

## Part 2 — Installing the ESP32 "board support" (do this once)

The first time you build, PlatformIO will automatically download the special
software for the ESP32 chip. You might be asked to confirm — say **yes**.

If you want to do it manually in PlatformIO:
1. Open the **PlatformIO** tab (the alien-head icon 🛸 on the left).
2. Click the **boards** icon (it looks like a little computer chip).
3. Search for **"esp32"** and install **"Espressif 32"** by *PlatformIO*
   (the `pioarduino` one). This project is set up to use it automatically.

> **Why this specific one?** The ESP32 needs a "toolchain" (the translator that
> turns code into chip-speak). We use the **pioarduino** version because the
> older default one had a bug that made the board get stuck in a restart loop.
> The project file already points at the right one, so you usually don't need
> to do anything here.

---

## Part 3 — Plugging in the ESP32

1. Plug the ESP32 into your computer with the **USB cable**.
2. A new "serial port" appears. It's how the computer talks to the board.
   - **Windows:** it shows up as `COM3`, `COM4`, etc. (check in Device Manager
     under "Ports"). You may need to install the **CP210x** or **CH340** USB
     driver if it's not recognized — a quick web search for "CP210x driver" or
     "CH340 driver" + your Windows version will find it.
   - **Mac / Linux:** it shows up as `/dev/ttyUSB0` or `/dev/cu.usbserial-...`

> 💡 **Tip:** if the board isn't recognized, try a different USB cable. Many
> cables only carry power and can't send data — that's the #1 reason beginners
> get stuck!

---

## Part 4 — Loading the program onto the board

1. Open this folder in PlatformIO (or VS Code with PlatformIO installed).
2. In the bottom bar, click **"Upload"** (the right-pointing arrow ➡️).
   - Or on the command line, in this folder, run:
     ```bash
     pio run -t upload
     ```
3. Wait. You'll see lots of text scroll by, ending with **"SUCCESS"**. 🎉

The program is now living inside the ESP32. You can **unplug it** now — it runs
on its own from any USB power (a wall charger, a power bank, even the USB port
of your monitor).

---

## Part 5 — Pairing it with your computer (like a real mouse)

Now make your computer think the box is a wireless mouse.

### On Windows
1. Open **Settings → Bluetooth & devices**.
2. Turn Bluetooth **On**, then click **"Add device" → "Bluetooth"**.
3. Wait for **"MX Master 3"** to appear, and click it.
4. Windows may show a pairing code — for a mouse there's usually nothing to
   type, just confirm. Done!

### On Mac
1. Open **System Settings → Bluetooth**.
2. Click **"MX Master 3"** when it appears and confirm pairing.

### On Linux
1. Open Bluetooth settings (or run `bluetoothctl`).
2. `scan on`, wait for **MX Master 3**, then `pair <its address>` and `trust <its address>`.

Once paired, the computer treats it as a normal mouse. **Within 90 seconds you
should see the cursor twitch in a tiny circle all by itself.** That's the
jiggler working!

> **You can pair up to 4 computers.** Pair them **one at a time** (wait for each
> to finish before starting the next). The box then keeps all of them awake.

---

## Part 6 — Changing the settings (the fun part!)

All the knobs live at the **top of the file `main/main.c`**. Open it and look
for these lines:

```c
#define JIGGLE_INTERVAL_MS (90 * 1000)   // how OFTEN to wiggle (milliseconds)
#define JIGGLE_RADIUS_PX   5             // how BIG the circle is (pixels)
#define JIGGLE_STEPS       8             // how many little steps in the circle
#define JIGGLE_STEP_MS     60            // how FAST each step is (milliseconds)
```

Here's what each one does, in plain words:

| Knob | Plain-English meaning | Bigger number = |
|------|----------------------|-----------------|
| `JIGGLE_INTERVAL_MS` | Wait this long between wiggles. `90 * 1000` = 90,000 milliseconds = **90 seconds**. | wiggles **less** often |
| `JIGGLE_RADIUS_PX` | The size of the circle, in pixels. `5` is a tiny circle. | **bigger** circle |
| `JIGGLE_STEPS` | How many little moves make up one circle. | smoother but slower circle |
| `JIGGLE_STEP_MS` | Pause between each little move. `60` = quick. | **slower** circle |

### Try these fun experiments

- **Wiggle every 5 minutes instead:** change `(90 * 1000)` to `(300 * 1000)`.
- **Make a bigger, slower circle:** change `JIGGLE_RADIUS_PX` to `30` and
  `JIGGLE_STEPS` to `20`.
- **Make it wiggle super fast:** change `JIGGLE_STEP_MS` to `30`.

After any change, click **Upload** again (or run `pio run -t upload`) to send
the new version to the board.

> ⚠️ **One rule:** keep each little step **at least 3–4 pixels**. If the steps
> are too tiny, some computers think it's "noise" and ignore it — and then the
> computer falls asleep again! Bigger steps = the computer definitely notices.

---

## How to change the name it pretends to be

Want it to call itself something else? In `main/main.c`, find:

```c
#define DEV_NAME "MX Master 3"
```

Change `"MX Master 3"` to any name you like, then Upload again. (If your
computer already paired with the old name, you may need to "Remove device" and
pair again so it learns the new name.)

---

## Troubleshooting (when things go sideways)

**"The board isn't recognized / no COM port"**
→ Try a different **data** USB cable. Install the CP210x/CH340 driver. Try a
different USB port.

**"Upload fails" or it gets stuck**
→ Make sure you're using the **pioarduino** ESP32 platform (the project file
already sets this). Unplug and replug the board, then upload again. If it's
*really* stuck, hold the boot button while plugging in to force "download mode."

**"It pairs but the cursor never moves"**
→ Wait a full wiggle interval (90 seconds by default). Make sure the steps are
big enough (≥ 4 pixels — see the rule above). Check the board still has power.

**"It connected, then dropped / won't reconnect"**
→ This is usually the *computer* holding onto an old memory of the mouse. On
Windows: **Settings → Bluetooth → Remove device**, then pair again. A restart
of the computer also clears it.

**"I paired 2 computers but only one wiggles"**
→ Pair them **one at a time**, and make sure each one finished pairing before
you started the next. The box supports up to 4 at once.

---

## A few grown-up notes (for the curious)

If you want to know the "real" words for the things above:

- The ESP32 uses **Bluetooth Low Energy (BLE)** and speaks the **HOGP** profile
  (HID over GATT Profile) — the standard that lets a BLE device act as a mouse.
- The code uses a library called **NimBLE** running on **ESP-IDF** (Espressif's
  official toolkit), built with **PlatformIO**.
- Pairings are saved in the board's memory (**NVS**) so they survive power
  loss — that's why your computers reconnect automatically after a restart.
- The wiggle is a **closed circle**: it adds up to zero movement, so the cursor
  always ends where it started.

---

## Project files (what each one is)

```
mouse-jiggler/
├── main/
│   └── main.c        ← THE program. All the settings are at the top.
├── platformio.ini    ← tells PlatformIO which board + tools to use
├── sdkconfig.defaults← Bluetooth settings (how many computers, memory, etc.)
├── CMakeLists.txt    ← build instructions (you can ignore this)
└── README.md         ← this guide!
```

---

## You did it! 🎉

You built a little robot mouse that keeps computers awake. That's real
engineering: you combined **electronics** (the ESP32), **code** (C on main.c),
and **Bluetooth** (how devices talk) to solve a real problem.

Want to go further? Try adding a switch to turn it on/off, or a battery so it's
truly wireless, or make it wiggle for a *specific* amount of time then stop.
The sky's the limit!

---

*Made as a fun learning project. Use responsibly and only on computers you're
allowed to use.*