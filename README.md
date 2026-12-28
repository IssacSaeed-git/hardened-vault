# Two Arduino builds, one board

Two course projects, a year apart, both on an Arduino UNO.

![Hardened Vault and Smart Barrier System](docs/card.png)

## [Hardened Vault](hardened-vault/)

This term, for Embedded Systems with Dr. Salman. A keypad safe that checks a 4-digit PIN **and** the rhythm you type it in: how long each key is held, and how long you pause between keys. Both have to match the enrolled profile, which lives in EEPROM.

[Code and README](hardened-vault/) · [The sketch](hardened-vault/hardened_vault.ino)

## [Smart Barrier System](smart-barrier/)

Last year, for an IoT course with Dr. Soheir. An ultrasonic sensor spots a car within about 30 cm, the servo lifts the barrier arm, the buzzer sounds and the LED turns from red to green. The arm and the green LED work together and stop together once the car has passed.

[Code and README](smart-barrier/) · [The sketch](smart-barrier/smart_barrier.ino)

## Repository layout

```
hardened-vault/     the vault sketch and its README
smart-barrier/      the barrier sketch and its README
docs/               the overview card and photos of both builds
```

Both sketches are written in the same bare-metal style: registers driven directly, the servo on Timer1, the LCD driven by hand over I2C. No Arduino libraries beyond the core.
