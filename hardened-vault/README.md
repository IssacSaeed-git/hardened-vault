# Hardened Vault

An Arduino UNO keypad safe that opens on a 4-digit PIN **and** the way you type it.

Course project for Embedded Systems, Dr. Salman.

![Hardened Vault](../docs/vault-front.jpg)

## What it does

A 4-digit PIN is 10,000 combinations, and anyone standing behind you can watch you type it. So this safe checks a second thing as well: how long you hold each key and how long you pause between keys. The digits have to be right and the typing has to fall inside a tolerance band learned from your own enrollment. Only then does the servo bolt retract.

Detect, decide, move: read the keys with timing, compare the PIN and the rhythm profile, drive the servo.

## Two factors

| factor | what is checked |
| --- | --- |
| PIN | 4 digits, compared against the stored PIN |
| Rhythm | average key hold time plus the three gaps between keys, each inside a learned tolerance |

Both must pass. A correct PIN typed with the wrong rhythm is denied, and the screen says how many of the four rhythm features were inside the band.

## Hardware

- Arduino UNO
- 4x4 membrane keypad. The code accepts digits, `*` and `#`; the A to D keys are on the keypad and ignored as PIN digits.
- 16x2 character LCD on a PCF8574 I2C backpack
- SG90 servo, driving the bolt
- Active buzzer
- Three LEDs (white, green, red) with 220 ohm resistors
- The wooden box, built by hand: red front, blue sides, LCD behind a cut window, keypad on the door, latch on the edge

## Pin mapping

| part | Arduino pin | notes |
| --- | --- | --- |
| Keypad rows R1..R4 | D2, D3, D4, D5 | outputs, idle high |
| Keypad columns C1..C4 | A0, A1, A2, A3 | inputs with pull-ups |
| LCD SDA | A4 | I2C |
| LCD SCL | A5 | I2C |
| Buzzer | D8 | PB0, toggled in software |
| Servo signal | D9 | PB1, Timer1 fast PWM |
| LED white | D10 | PB2, inside light, on while the vault is open |
| LED green | D11 | PB3, granted |
| LED red | D12 | PB4, denied and duress |

The LCD backpack address in this build is `0x27`, set by `LCD_I2C_ADDR`. A PCF8574A board answers at `0x3F` instead, which is what SimulIDE's I2C-to-parallel component uses; change the define if your backpack is the `0x3F` kind.

Servo timing: Timer1 fast PWM, prescaler 8, `ICR1 = 39999` for a 20 ms frame. `OCR1A = 2000` is a 1.0 ms pulse, the bolt closed at 0 degrees; `OCR1A = 4000` is 2.0 ms, the bolt open at 90 degrees.

## How the rhythm check works

Four features are taken from each entry:

- `f[0]`: the average of the four key hold times, in milliseconds (press to release).
- `f[1]`, `f[2]`, `f[3]`: the three gaps, each measured from the release of one key to the press of the next.

**Enrollment** (`ENROLL_SAMPLES 3`) takes three passes. The first pass sets the PIN. Every later pass must repeat the same four digits, or enrollment starts over. The device shows `1/3`, `2/3`, `3/3` as it goes. A duress PIN is enrolled at the end, or skipped with `*`.

**Building the band** happens per feature:

1. Take the mean of the three enrollment samples.
2. Take the largest deviation of any sample from that mean.
3. Tolerance is `2.5` times that deviation (`TOL_FACTOR`), with a floor of 60 ms for hold time and 90 ms for gaps (`MIN_TOL_DWELL`, `MIN_TOL_GAP`). The floors stop a very consistent enrollment from producing a band so narrow that the safe will not open.

**Checking** counts how many of the four features land inside their band, and opens when at least three do (`MATCH_NEEDED = N_FEAT - 1`). One feature is allowed to miss.

## What is stored in EEPROM

The learned profile, not the raw enrollment samples: the PIN, the duress PIN, and the mean and tolerance for each of the four features, behind a magic byte so a blank chip is not mistaken for a real profile. A power cut does not wipe the safe.

The attempt log is also in EEPROM: the last 10 attempts as a ring buffer, each record holding the minute counter since power on and the result (granted, denied, duress).

## Using it

- **Open:** type the 4 digits. Correct PIN and matching rhythm: green LED, white inside light, bolt retracts, two rising beeps. The bolt stays open until `#` is pressed. Nothing closes it on its own.
- **Denied:** wrong PIN, or right PIN with the wrong rhythm. The red LED blinks for about 3 seconds and the screen shows the reason, or `rhythm 2/4` when the timing was the problem.
- **Duress PIN:** opens the vault and looks normal, but the red LED lights and the buzzer sounds five low beeps. Logged as a duress attempt.
- **Lockout:** after 3 failed attempts the safe waits 5 seconds, then 15 seconds, then 60 seconds for each further burst.
- **Menu:** press `#` before typing any digit. `1` changes the PIN (it asks for the current PIN first, then re-enrolls the rhythm), `2` opens the attempt log, `*` exits.
- **Attempt log:** browsed with `1` for older, `2` for newer, `*` to leave.

## Building it

Open `hardened_vault/hardened_vault.ino` in the Arduino IDE, select the UNO board and its port, and upload. The only library used is `Wire`, which ships with the IDE. Everything else is bare register access: the keypad is scanned directly, the servo PWM is Timer1, the LCD is driven by hand over I2C, and the buzzer is toggled in software.

The sketch uses the core's `millis()` rather than its own Timer0 interrupt, because the Arduino core already owns Timer0.

## Limitations

This is a course demo, not real security. Being straight about what it is not:

- **Rhythm is a weak second factor.** Someone who watches you type can approximate your timing, and a recording can be replayed by a person with steady hands. It raises the effort of a shoulder-surfing attack; it does not stop a determined one.
- **The tolerance band is a compromise, not a measurement.** Too tight and the owner cannot open the safe when tired; too loose and it stops telling people apart. Three enrollment passes is a very small sample to learn from, and the rhythm of one entry varies with mood, temperature and how the keypad is mounted.
- **The PIN and duress PIN are stored in EEPROM as plain bytes.** Anyone with the box and an ISP programmer can read them. There is no encryption and no secure element.
- **No tamper detection.** There is no reed switch on the door and no case switch, so nothing notices the box being forced or opened. The log records minutes since power on, not wall clock time, so it resets on every power cycle.
- **Single user.** One enrolled profile, one PIN. There is no way to enroll a second person without overwriting the first.
- **The display never showed text in this build.** The I2C backpack was mounted backwards, the 16-pin header was desoldered and re-soldered to flip it, and some traces were damaged in the process. The backpack answers on the I2C bus and the code drives the LCD normally, but no readable characters ever appeared. Every screen is therefore mirrored to the Serial Monitor at 9600 baud, and the demo ran with a laptop as the display.

## Photos

| | |
| --- | --- |
| ![Closed](../docs/vault-front.jpg) | ![Open](../docs/vault-open.jpg) |
| Closed, LCD window and keypad on the door | Open, bolt and wiring inside |

![Side](../docs/vault-side.jpg)

The LCD window is dark in these photos. It never showed text, which is the limitation above, not a camera problem.

## Files

```
hardened_vault.ino   the sketch
README.md            this file
```

Photos and the overview card live in `../docs/`. The other project in this repository is the [Smart Barrier System](../smart-barrier/).

![Hardened Vault wiring diagram](../docs/vault-wiring.png)
