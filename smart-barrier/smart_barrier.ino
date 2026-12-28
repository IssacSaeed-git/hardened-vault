/*
 * Smart Barrier System - Arduino IDE version
 *
 * A rebuild of last year's IoT course project logic, written from a
 * description of how it behaved: an HC-SR04 ultrasonic sensor watches the
 * lane, and when a car comes within about 30 cm the barrier arm lifts, the
 * buzzer sounds, and the status LED turns from red to green. The arm and the
 * green LED stay on together while the car is in front of the sensor, and
 * both go back together once the car has passed.
 *
 * This is a reconstruction, not the original file. See README.md.
 *
 * Written in the same bare-metal style as the vault sketch: direct register
 * access for the pins, Timer1 for the servo, no Arduino libraries beyond the
 * core's millis(), micros() and Serial.
 *
 * WIRING
 *   HC-SR04 TRIG -> D7        HC-SR04 ECHO -> D6
 *   Servo signal -> D9        Buzzer +     -> D8
 *   LED red      -> D12 through 220R to GND    (barrier shut)
 *   LED green    -> D11 through 220R to GND    (barrier open)
 */

#include <avr/io.h>
#include <util/delay.h>

/* ----------------------------- settings ------------------------------ */
#define DETECT_CM        30     /* closer than this counts as a car       */
#define NO_ECHO_CM       999    /* returned when no echo came back        */
#define DETECT_CONFIRM   2      /* readings in a row to believe a car     */
#define CLEAR_CONFIRM    3      /* readings in a row to believe it is gone*/
#define CLOSE_DELAY_MS   600    /* wait after it leaves, then close       */
#define MEASURE_MS       60     /* HC-SR04 wants this much between pings  */

/* ------------------------------- pins -------------------------------- */
#define TRIG_DDR    DDRD
#define TRIG_PORT   PORTD
#define TRIG_BIT    PD7          /* D7  */

#define ECHO_DDR    DDRD
#define ECHO_PIN    PIND
#define ECHO_BIT    PD6          /* D6  */

#define OUT_DDR     DDRB
#define OUT_PORT    PORTB
#define BUZZER_BIT  PB0          /* D8  */
#define LED_GREEN   PB3          /* D11 */
#define LED_RED     PB4          /* D12 */

/* ------------------------------ timing ------------------------------- */
static void delay_ms_safe(uint16_t ms) {
    uint32_t start = millis();
    while (millis() - start < (uint32_t)ms) { }
}

static void delay_us_var(uint16_t us) {
    uint16_t n = (uint16_t)(us * 4);        /* about 4 cycles per pass at 16 MHz */
    while (n--) __asm__ __volatile__("nop");
}

/* ------------------------------- servo ------------------------------- */
/* Timer1 fast PWM, prescaler 8: 1 tick = 0.5 us, ICR1 = 39999 -> 20 ms */
static void servo_init(void) {
    OUT_DDR |= (1 << PB1);
    TCCR1A = (1 << COM1A1) | (1 << WGM11);
    TCCR1B = (1 << WGM13) | (1 << WGM12) | (1 << CS11);
    ICR1 = 39999;
    OCR1A = 1000;                    /* 0.5 ms, parked before the first move */
}

static void gate_close(void) { OCR1A = 2000; }   /* 1.0 ms -> 0 deg, arm down  */
static void gate_open(void)  { OCR1A = 4000; }   /* 2.0 ms -> 90 deg, arm up   */

/* -------------------------------- leds ------------------------------- */
static void leds_init(void) {
    OUT_DDR |= (1 << LED_RED) | (1 << LED_GREEN);
    OUT_PORT &= (uint8_t)~((1 << LED_RED) | (1 << LED_GREEN));
}

static void led_red(uint8_t on) {
    if (on) OUT_PORT |= (1 << LED_RED);
    else    OUT_PORT &= (uint8_t)~(1 << LED_RED);
}

static void led_green(uint8_t on) {
    if (on) OUT_PORT |= (1 << LED_GREEN);
    else    OUT_PORT &= (uint8_t)~(1 << LED_GREEN);
}

/* ------------------------------- buzzer ------------------------------ */
static void beep(uint16_t ms, uint16_t freq) {
    uint16_t half   = (uint16_t)(500000UL / (uint32_t)freq);
    uint16_t cycles = (uint16_t)(((uint32_t)ms * 1000UL) / (2UL * (uint32_t)half));
    if (cycles == 0) cycles = 1;
    while (cycles--) {
        OUT_PORT |= (1 << BUZZER_BIT);
        delay_us_var(half);
        OUT_PORT &= (uint8_t)~(1 << BUZZER_BIT);
        delay_us_var(half);
    }
}

/* ------------------------------- sensor ------------------------------ */
static void sensor_init(void) {
    TRIG_DDR |= (1 << TRIG_BIT);         /* trigger: output, idle low */
    TRIG_PORT &= (uint8_t)~(1 << TRIG_BIT);
    ECHO_DDR &= (uint8_t)~(1 << ECHO_BIT);  /* echo: input */
}

/* one ping, distance in cm, or NO_ECHO_CM if the pulse never came back */
static uint16_t measure_cm(void) {
    uint32_t start, width;

    TRIG_PORT &= (uint8_t)~(1 << TRIG_BIT);
    _delay_us(2);
    TRIG_PORT |= (1 << TRIG_BIT);
    _delay_us(10);
    TRIG_PORT &= (uint8_t)~(1 << TRIG_BIT);

    start = micros();                    /* wait for the echo to rise */
    while (!(ECHO_PIN & (1 << ECHO_BIT))) {
        if (micros() - start > 30000UL) return NO_ECHO_CM;
    }

    start = micros();                    /* measure how long it stays high */
    while (ECHO_PIN & (1 << ECHO_BIT)) {
        if (micros() - start > 30000UL) return NO_ECHO_CM;
    }
    width = micros() - start;

    return (uint16_t)(width / 58UL);     /* 58 us per cm, round trip */
}

/* ---------------------------- state machine -------------------------- */
typedef enum {
    ST_IDLE = 0,        /* arm down, red LED on                    */
    ST_OPEN             /* arm up, green LED on, waiting for the car */
} state_t;

static state_t   g_state = ST_IDLE;
static uint8_t   g_seen;         /* readings in a row with a car    */
static uint8_t   g_clear;        /* readings in a row without one   */
static uint32_t  g_last_ping;

static void enter_idle(void) {
    gate_close();
    led_green(0);
    led_red(1);
    g_state = ST_IDLE;
    g_clear = 0;
    Serial.println(F("BARRIER CLOSED"));
}

static void enter_open(void) {
    gate_open();
    led_red(0);
    led_green(1);                    /* green and the arm move together */
    g_state = ST_OPEN;
    g_seen = 0;
    beep(120, 1800);
    Serial.println(F("BARRIER OPEN"));
}

void setup(void) {
    Serial.begin(9600);
    leds_init();
    servo_init();
    sensor_init();

    OUT_DDR |= (1 << BUZZER_BIT);
    OUT_PORT &= (uint8_t)~(1 << BUZZER_BIT);

    enter_idle();
    g_last_ping = millis();
}

void loop(void) {
    uint32_t now = millis();
    uint16_t cm;

    if (now - g_last_ping < MEASURE_MS) return;   /* one ping every 60 ms */
    g_last_ping = now;

    cm = measure_cm();

    if (g_state == ST_IDLE) {
        if (cm <= DETECT_CM) {
            if (g_seen < 255) g_seen++;
            if (g_seen >= DETECT_CONFIRM) enter_open();
        } else {
            g_seen = 0;                       /* one stray reading proves nothing */
        }
        return;
    }

    /* open: the arm stays up while the car is there, and comes down only
       after CLEAR_CONFIRM readings in a row say it has gone */
    if (cm <= DETECT_CM) {
        g_clear = 0;
        return;
    }

    if (g_clear < 255) g_clear++;
    if (g_clear < CLEAR_CONFIRM) return;

    delay_ms_safe(CLOSE_DELAY_MS);
    beep(80, 1200);
    enter_idle();
}
