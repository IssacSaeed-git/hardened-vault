# Smart Barrier System

An ultrasonic car barrier on an Arduino UNO. A car comes within 30 cm, the arm lifts, the buzzer sounds, the status LED goes green. The car passes and the arm comes back down.

![The barrier on the bench](../docs/barrier.jpg)

## What it does

An HC-SR04 ultrasonic sensor watches the lane. When a car comes within about 30 cm:

1. the servo lifts the barrier arm,
2. the buzzer sounds,
3. the status LED turns from red to green.

The arm and the green LED stay on together while the car is in front of the sensor. Once the car has passed, both go back together: the arm comes down, the green LED goes off and the red one comes back on.

## Parts

- Arduino UNO
- HC-SR04 ultrasonic distance sensor
- SG90 servo, driving the barrier arm
- Active buzzer
- Red and green LEDs with 220 ohm resistors
- The barrier arm and its stand

## Pins

| part | Arduino pin | notes |
| --- | --- | --- |
| HC-SR04 TRIG | D7 | output, 10 us pulse |
| HC-SR04 ECHO | D6 | input, pulse width is the distance |
| Servo signal | D9 | PB1, Timer1 fast PWM |
| Buzzer | D8 | PB0, toggled in software |
| LED red | D12 | PB4, 220 ohm to GND, barrier shut |
| LED green | D11 | PB3, 220 ohm to GND, barrier open |

The HC-SR04 runs from 5 V and its echo pin drives 5 V, which the UNO reads directly. No level shifting needed.

Servo timing: Timer1 fast PWM, prescaler 8, `ICR1 = 39999` for a 20 ms frame. `OCR1A = 2000` is a 1.0 ms pulse, the arm down at 0 degrees. `OCR1A = 4000` is 2.0 ms, the arm up at 90 degrees.

## How it works

Two states, with a counter in each direction so that a single bad echo reading does not move the arm.

**IDLE.** Arm down, red LED on. The sensor is pinged every 60 ms, which is the shortest interval the HC-SR04 tolerates without hearing its own last ping. Two readings in a row at 30 cm or closer and the barrier opens.

**OPEN.** Arm up, green LED on. The arm stays up for as long as the readings keep coming back at 30 cm or closer. Three readings in a row beyond 30 cm, or no echo at all, count as the car having passed. The sketch then waits 600 ms, beeps, and closes: arm down, green off, red on.

Distance is the echo pulse width in microseconds divided by 58. If no echo comes back within 30 ms, the reading is treated as nothing there, which is what an empty lane looks like.

The state machine is the whole program: `measure_cm()` returns a distance, `loop()` decides whether that distance means open or close, and `enter_open()` and `enter_idle()` are the only two places that touch the servo and the LEDs. The Serial Monitor at 9600 baud prints `BARRIER OPEN` and `BARRIER CLOSED` as they happen, which is enough to follow the logic on a bench.

## Tuning

| define | value | what it does |
| --- | --- | --- |
| `DETECT_CM` | 30 | how close a car has to be to open the arm |
| `DETECT_CONFIRM` | 2 | readings in a row needed to open |
| `CLEAR_CONFIRM` | 3 | readings in a row needed to count the car as gone |
| `CLOSE_DELAY_MS` | 600 | pause between "car gone" and the arm coming down |
| `MEASURE_MS` | 60 | gap between pings |

These are the values to change first when the barrier is mounted somewhere new. A sensor pointed along a lane at knee height reads differently from one pointed down at a ramp, and the arm speed sets how long `CLOSE_DELAY_MS` needs to be.

## Building it

Open `smart_barrier.ino` in the Arduino IDE, choose the UNO board and its port, and upload. Nothing to install: the pins are driven through registers directly and the servo PWM is Timer1. The only core calls used are `millis()`, `micros()` and `Serial`.

The folder is named `smart-barrier` to match the repository layout. The Arduino IDE wants a sketch's folder to share its name, so it offers to move the file into a `smart_barrier` folder the first time you open it. Let it.

Wiring, in order:

1. HC-SR04 VCC to 5V, GND to GND, TRIG to D7, ECHO to D6.
2. Servo: brown to GND, red to 5V, orange signal to D9.
3. Buzzer: positive to D8, negative to GND.
4. LEDs: red anode to D12 through 220 ohm, green anode to D11 through 220 ohm, both cathodes to GND.

Power the servo from a supply that can give it current. A servo stalling against an arm will brown out an UNO running off USB.

## Design notes

- **One sensor and no direction.** Anything within 30 cm opens the arm: a car, a person, a cat. The sensor cannot tell which way something is moving, only how far away it is.
- **No obstruction safety.** If the car gets so close that the echo does not come back, or slips out of the sensor's cone, the sketch reads "clear" and the arm will come down. `CLEAR_CONFIRM` and the 600 ms delay make that less likely, not impossible. A second sensor or a loop detector under the road would fix it properly.
- **Fixed threshold.** 30 cm is a constant, not a calibrated value. How high the sensor is mounted and at what angle both change the reading.
- **The servo holds the arm by PWM alone.** A longer arm wants a spring or a counterweight so the servo is not fighting gravity the whole time it is up.
- **No manual override.** There is no button to open the barrier by hand and no way to freeze it open.

## Files

```
smart_barrier.ino   the sketch
```

![Smart Barrier wiring diagram](../docs/barrier-wiring.png)
