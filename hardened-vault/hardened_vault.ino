/*
 * Keypad lock with typing-rhythm check - Arduino IDE version
 * Same logic and same registers as keypad_lock.c, but written as a sketch so
 * you can open it, read it and compile it inside the Arduino IDE.
 *
 * Difference from the .c file: the Arduino core already owns Timer0 for
 * millis(), so this version uses the built-in millis() instead of its own
 * Timer0 interrupt. Everything else (LCD by hand, keypad scan, Timer1 servo
 * PWM, buzzer) is identical.
 *
 * WIRING
 *   Keypad rows R1..R4 -> D2 D3 D4 D5      Keypad cols C1..C4 -> A0 A1 A2 A3
 *   LCD 16x2 on a PCF8574A I2C backpack:
 *        SDA -> A4, SCL -> A5, VCC -> 5V, GND -> GND   (address 0x3F)
 *        The backpack plugs straight onto the LCD's 16 pins, chip facing away.
 *   Servo signal -> D9, Buzzer + -> D8
 *   LED white    -> D10 (PB2) through 220R to GND   (inside: light while open)
 *   LED green    -> D11 (PB3) through 220R to GND   (outside: open / OK)
 *   LED red      -> D12 (PB4) through 220R to GND   (outside: denied / duress)
 *
 *   Long press '#' for 1 second -> change the PIN (re-enroll)
 *   Long press '*' for 1 second -> browse the attempt log
 */

#include <avr/io.h>
#include <avr/eeprom.h>
#include <util/delay.h>
#include <string.h>
#include <stdio.h>
#include <Wire.h>          /* ships with the Arduino IDE, nothing to install */

/* ----------------------------- settings ------------------------------ */
#define PIN_LEN         4
#define N_GAP           (PIN_LEN - 1)
#define ENROLL_SAMPLES  3
#define N_FEAT          4

/* --- how strict the rhythm check is ---------------------------------
   bigger numbers = easier to open.
   MIN_TOL_GAP   : how far each gap between keys may drift (ms)
   MIN_TOL_DWELL : how far the hold time of each key may drift (ms)
   TOL_FACTOR    : tolerance = TOL_FACTOR x (spread seen while teaching)
   MATCH_NEEDED  : how many of the 4 features must match.
                   3 = one of them may miss.  4 = all of them.
   -------------------------------------------------------------------- */
#define MIN_TOL_GAP     90.0f
#define MIN_TOL_DWELL   60.0f
#define TOL_FACTOR      2.5f
#define MATCH_NEEDED    (N_FEAT - 1)

#define MAX_ATTEMPTS    3
#define LOCKOUT_MS      30000UL
#define SIGNAL_MS       3000U     /* how long green / red stay on after a code */

/* ------------------------------- data -------------------------------- */
typedef struct {
    char     digits[PIN_LEN];
    uint16_t dwell[PIN_LEN];
    uint16_t gap[N_GAP];
} entry_t;

typedef struct {
    char    pin[PIN_LEN];
    char    duress[PIN_LEN];
    float   mean[N_FEAT];
    float   tol[N_FEAT];
} profile_t;

/* attempt-log record: minutes since power on + the result */
#define LOG_N 10

typedef struct {
    uint16_t min;
    uint8_t  res;                    /* 0 granted, 1 denied, 2 duress */
} log_t;

static profile_t profile;

/* ---------------------------- eeprom --------------------------------- */
/* The PIN and the learned rhythm band live here so a power cut does not
   wipe them. EE_MAGIC marks the EEPROM as holding a real profile.        */
#define EE_MAGIC 0xA6

static uint8_t   ee_magic   EEMEM;
static profile_t ee_profile EEMEM;

static void profile_save(void) {
    eeprom_write_block((const void *)&profile, (void *)&ee_profile, sizeof(profile));
    eeprom_update_byte(&ee_magic, EE_MAGIC);
}

/* 1 = a saved profile was loaded, 0 = nothing saved yet */
static uint8_t profile_load(void) {
    if (eeprom_read_byte(&ee_magic) != EE_MAGIC) return 0;
    eeprom_read_block((void *)&profile, (const void *)&ee_profile, sizeof(profile));
    return 1;
}

/* --------------------------- attempt log ----------------------------- */
/* Last LOG_N attempts, newest last in the ring. Each record is the minute
   counter since power on plus the result, so the safe keeps a history even
   when nobody is watching it.                                           */
static log_t   logbuf[LOG_N];
static uint8_t log_head;             /* next slot to write */
static uint8_t log_cnt;

static log_t   ee_log[LOG_N] EEMEM;
static uint8_t ee_log_head   EEMEM;
static uint8_t ee_log_cnt    EEMEM;
static uint8_t ee_log_magic  EEMEM;

static void log_load(void) {
    if (eeprom_read_byte(&ee_log_magic) != EE_MAGIC) {
        memset(logbuf, 0, sizeof(logbuf));
        log_head = 0;
        log_cnt  = 0;
        return;
    }
    eeprom_read_block((void *)logbuf, (const void *)&ee_log, sizeof(logbuf));
    log_head = eeprom_read_byte(&ee_log_head);
    log_cnt  = eeprom_read_byte(&ee_log_cnt);
    if (log_head >= LOG_N) log_head = 0;
    if (log_cnt > LOG_N)   log_cnt  = LOG_N;
}

static void log_add(uint8_t res) {
    logbuf[log_head].min = (uint16_t)(millis() / 60000UL);
    logbuf[log_head].res = res;
    log_head = (uint8_t)((log_head + 1) % LOG_N);
    if (log_cnt < LOG_N) log_cnt++;

    eeprom_write_block((const void *)logbuf, (void *)&ee_log, sizeof(logbuf));
    eeprom_update_byte(&ee_log_head, log_head);
    eeprom_update_byte(&ee_log_cnt, log_cnt);
    eeprom_update_byte(&ee_log_magic, EE_MAGIC);
}

/* i = 0 is the newest record */
static void log_get(uint8_t i, log_t *r) {
    uint8_t idx = (uint8_t)((log_head + LOG_N - 1 - i) % LOG_N);
    *r = logbuf[idx];
}

/* ------------------------------- lcd --------------------------------- */
/* 16x2 LCD through a PCF8574A I2C backpack, driven by hand on top of the
   Wire library. Backpack pin map: P0=RS P1=RW P2=EN P3=backlight
   P4..P7 = D4..D7.  A PCF8574A sits at 0x3F; a plain PCF8574 sits at 0x27. */
#define LCD_I2C_ADDR  0x27
#define LCD_BL        0x08               /* backlight on */

static void delay_ms(uint16_t ms);
static void lcd_nibble(uint8_t n);

static void lcd_write(uint8_t v) {
    Wire.beginTransmission(LCD_I2C_ADDR);
    Wire.write(v);
    Wire.endTransmission();
}

/* put one nibble on P4..P7 with RS as asked, then pulse EN */
static void lcd_nibble_rs(uint8_t n, uint8_t rs) {
    uint8_t d = (uint8_t)(((n & 0x0F) << 4) | LCD_BL | (rs ? 0x01 : 0x00));
    lcd_write(d);                    /* EN low  */
    lcd_write((uint8_t)(d | 0x04));  /* EN high */
    _delay_us(3);
    lcd_write(d);                    /* EN low: latch */
    _delay_us(60);
}

static void lcd_nibble(uint8_t n) { lcd_nibble_rs(n, 0); }

static void lcd_cmd(uint8_t c) {
    lcd_nibble((uint8_t)(c >> 4));
    lcd_nibble((uint8_t)(c & 0x0F));
    if (c < 4) delay_ms(2);
}

static void lcd_data(uint8_t d) {
    lcd_nibble_rs((uint8_t)(d >> 4), 1);
    lcd_nibble_rs((uint8_t)(d & 0x0F), 1);
}

static void lcd_init(void) {
    Serial.begin(9600);
    Wire.begin();
    delay_ms(50);
    lcd_nibble(0x03); delay_ms(5);
    lcd_nibble(0x03); delay_ms(5);
    lcd_nibble(0x03); delay_ms(1);
    lcd_nibble(0x02); delay_ms(1);   /* switch to 4-bit */
    lcd_cmd(0x28);                   /* 4-bit, 2 lines, 5x8 */
    lcd_cmd(0x0C);                   /* display on, no cursor */
    lcd_cmd(0x06);                   /* entry mode */
    lcd_cmd(0x01);
    delay_ms(2);
}

static void lcd_gotoxy(uint8_t col, uint8_t row) {
    lcd_cmd(0x80 | (row ? 0x40 : 0x00) | (col & 0x0F));
}

static void lcd_puts(const char *s) {
    while (*s) lcd_data((uint8_t)*s++);
}

static void lcd_line(const char *top, const char *bottom) {
    uint8_t i;
    lcd_gotoxy(0, 0);
    for (i = 0; i < 16; i++) lcd_data(' ');
    lcd_gotoxy(0, 0);
    lcd_puts(top);
    lcd_gotoxy(0, 1);
    for (i = 0; i < 16; i++) lcd_data(' ');
    lcd_gotoxy(0, 1);
    lcd_puts(bottom);

    Serial.print(top);
    Serial.print("  |  ");
    Serial.println(bottom);
}

/* ------------------------------ timing ------------------------------- */
/* millis() comes from the Arduino core in this version */

static void delay_ms(uint16_t ms) {
    uint32_t start = millis();
    while (millis() - start < (uint32_t)ms) { }
}

/* _delay_us only accepts compile-time constants, so the buzzer needs this */
static void delay_us_var(uint16_t us) {
    uint16_t n = (uint16_t)(us * 4);        /* about 4 cycles per pass at 16 MHz */
    while (n--) __asm__ __volatile__("nop");
}

/* ------------------------------ servo -------------------------------- */
/* Timer1 fast PWM, prescaler 8: 1 tick = 0.5 us, ICR1 = 40000 -> 20 ms */
static void servo_init(void) {
    DDRB |= (1 << PB1);
    TCCR1A = (1 << COM1A1) | (1 << WGM11);
    TCCR1B = (1 << WGM13) | (1 << WGM12) | (1 << CS11);
    ICR1 = 39999;
    OCR1A = 2000;                    /* 1.0 ms -> 0 deg */
}

static void servo_pulse(uint16_t ticks) { OCR1A = ticks; }
static void lock_close(void) { servo_pulse(2000); }   /* 0 deg   */
static void lock_open(void)  { servo_pulse(4000); }   /* 90 deg  */

/* ------------------------------- leds -------------------------------- */
/* outside, next to the keypad: green while a code is being entered and on a
   granted open, red on a denial and during the duress alarm.
   inside: the white light, on while the lock is open so there is light to
   walk in.                                                              */
static void leds_init(void) {
    DDRB |= (1 << PB2) | (1 << PB3) | (1 << PB4);   /* D10 white, D11 green, D12 red */
    PORTB &= (uint8_t)~((1 << PB2) | (1 << PB3) | (1 << PB4));
}

static void led_green(uint8_t on) {
    if (on) PORTB |= (1 << PB3);
    else    PORTB &= (uint8_t)~(1 << PB3);
}

static void led_red(uint8_t on) {
    if (on) PORTB |= (1 << PB4);
    else    PORTB &= (uint8_t)~(1 << PB4);
}

static void led_white(uint8_t on) {
    if (on) PORTB |= (1 << PB2);
    else    PORTB &= (uint8_t)~(1 << PB2);
}

/* ------------------------------ buzzer ------------------------------- */
static void beep(uint16_t ms, uint16_t freq) {
    uint16_t half   = (uint16_t)(500000UL / (uint32_t)freq);
    uint16_t cycles = (uint16_t)(((uint32_t)ms * 1000UL) / (2UL * (uint32_t)half));
    if (cycles == 0) cycles = 1;
    while (cycles--) {
        PORTB |= (1 << PB0);
        delay_us_var(half);
        PORTB &= ~(1 << PB0);
        delay_us_var(half);
    }
}

/* ------------------------------ keypad ------------------------------- */
static const char KEYS[4][4] = {
    {'1', '2', '3', 'A'},
    {'4', '5', '6', 'B'},
    {'7', '8', '9', 'C'},
    {'*', '0', '#', 'D'}
};

static void keypad_init(void) {
    DDRD |= 0x3C;                    /* PD2..PD5 rows: outputs */
    PORTD |= 0x3C;                   /* idle high */
    DDRC &= (uint8_t)~0x0F;          /* PC0..PC3 cols: inputs */
    PORTC |= 0x0F;                   /* pull-ups on */
}

static char keypad_raw(void) {
    uint8_t r, c;
    for (r = 0; r < 4; r++) {
        PORTD &= (uint8_t)~(1 << (2 + r));
        _delay_us(5);
        for (c = 0; c < 4; c++) {
            if ((PINC & (1 << c)) == 0) {
                PORTD |= (1 << (2 + r));
                return KEYS[r][c];
            }
        }
        PORTD |= (1 << (2 + r));
    }
    return 0;
}

static char key_timed(uint32_t *press_ms, uint32_t *release_ms) {
    char k = keypad_raw();
    if (k == 0) return 0;

    delay_ms(12);                    /* debounce */
    if (keypad_raw() != k) return 0;

    *press_ms = millis();
    while (keypad_raw() == k) { }    /* wait for release */
    *release_ms = millis();
    delay_ms(8);
    return k;
}

/* block until one key is pressed and released */
static char wait_key(void) {
    char k;
    for (;;) {
        k = keypad_raw();
        if (k) break;
    }
    delay_ms(15);
    while (keypad_raw() == k) { }
    delay_ms(10);
    return k;
}

/* browse the log: '1' older, '2' newer, '*' leaves */
static void log_view(void) {
    char  top[17], bot[17];
    log_t r;
    uint8_t i = 0;

    if (log_cnt == 0) {
        lcd_line("LOG", "empty");
        delay_ms(1000);
        return;
    }

    for (;;) {
        log_get(i, &r);
        snprintf(top, sizeof(top), "LOG %u/%u",
                 (unsigned)(i + 1), (unsigned)log_cnt);
        snprintf(bot, sizeof(bot), "%s %um",
                 (r.res == 0) ? "OK" : ((r.res == 2) ? "DURESS" : "DENIED"),
                 (unsigned)r.min);
        lcd_line(top, bot);

        char k = wait_key();
        if (k == '*') return;
        if (k == '1') { if (i + 1 < log_cnt) i++; }
        else if (k == '2') { if (i > 0) i--; }
    }
}

/* ---------------------------- entry capture -------------------------- */
/* 1 = full entry, 0 = cancelled with '*', 2 = '#' pressed first */
static uint8_t read_entry(entry_t *e) {
    uint8_t  n = 0;
    uint32_t prev_release = 0;

    while (n < PIN_LEN) {
        uint32_t press_ms = 0, release_ms = 0;
        char k = key_timed(&press_ms, &release_ms);
        if (k == 0) continue;

        if (k == '*') { beep(80, 600); return 0; }
        if (k == '#' && n == 0) { beep(80, 1200); return 2; }
        if (k == '#' || k == 'A' || k == 'B' || k == 'C' || k == 'D') continue;

        if (n > 0) e->gap[n - 1] = (uint16_t)(press_ms - prev_release);
        e->digits[n] = k;
        e->dwell[n]  = (uint16_t)(release_ms - press_ms);
        prev_release = release_ms;
        n++;

        lcd_gotoxy(4 + n - 1, 1);
        lcd_data('*');
        beep(50, 2000);
    }
    return 1;
}

/* f[0] = mean hold time, f[1..3] = the three gaps */
static void features_of(const entry_t *e, float f[N_FEAT]) {
    float sum = 0.0f;
    uint8_t i;
    for (i = 0; i < PIN_LEN; i++) sum += (float)e->dwell[i];
    f[0] = sum / (float)PIN_LEN;
    for (i = 0; i < N_GAP; i++) f[i + 1] = (float)e->gap[i];
}

static float fabs_f(float v) { return (v < 0.0f) ? -v : v; }

/* ---------------------------- enrollment ----------------------------- */
static void enroll(void) {
    static float samples[ENROLL_SAMPLES][N_FEAT];
    entry_t e;
    char    line[17];
    uint8_t s, i;

    lcd_line("SETUP", "type PIN 1/3");

    s = 0;
    while (s < ENROLL_SAMPLES) {
        snprintf(line, sizeof(line), "repeat %u/%u",
                 (unsigned)(s + 1), (unsigned)ENROLL_SAMPLES);
        lcd_line(s == 0 ? "SET YOUR PIN" : "TEACH RHYTHM", line);

        uint8_t got = read_entry(&e);
        if (got != 1) continue;              /* cancel or menu: redo sample */

        if (s == 0) {
            memcpy(profile.pin, e.digits, PIN_LEN);
        } else if (memcmp(profile.pin, e.digits, PIN_LEN) != 0) {
            lcd_line("PIN CHANGED", "start over");
            beep(500, 300);
            delay_ms(1200);
            s = 0;
            continue;
        }

        features_of(&e, samples[s]);
        lcd_line("SAVED", line);
        delay_ms(350);
        s++;
    }

    for (i = 0; i < N_FEAT; i++) {
        float sum = 0.0f, dev = 0.0f, m, t, floor_tol;
        for (s = 0; s < ENROLL_SAMPLES; s++) sum += samples[s][i];
        m = sum / (float)ENROLL_SAMPLES;
        for (s = 0; s < ENROLL_SAMPLES; s++) {
            float d = fabs_f(samples[s][i] - m);
            if (d > dev) dev = d;
        }
        floor_tol = (i == 0) ? MIN_TOL_DWELL : MIN_TOL_GAP;
        t = TOL_FACTOR * dev;
        profile.mean[i] = m;
        profile.tol[i]  = (t < floor_tol) ? floor_tol : t;
    }

    /* one more code: the duress PIN. '*' skips it. */
    for (;;) {
        lcd_line("DURESS PIN", "4 digits * =no");
        uint8_t g = read_entry(&e);
        if (g == 1) {
            memcpy(profile.duress, e.digits, PIN_LEN);
            break;
        }
        if (g == 0) {
            memcpy(profile.duress, "----", PIN_LEN);   /* disabled */
            break;
        }
    }

    profile_save();                  /* survives a power cut */
    lcd_line("READY", "lock is armed");
    beep(200, 1500);
    delay_ms(80);
    beep(200, 2000);
    delay_ms(600);
}

/* ----------------------------- checking ------------------------------ */
static uint8_t features_inside(const float f[N_FEAT]) {
    uint8_t inside = 0, i;
    for (i = 0; i < N_FEAT; i++) {
        if (fabs_f(f[i] - profile.mean[i]) <= profile.tol[i]) inside++;
    }
    return inside;
}

static void denied(const char *reason) {
    uint8_t i;
    lcd_line("DENIED", reason);
    beep(800, 300);
    for (i = 0; i < 10; i++) {           /* red blinks for about 3 s */
        led_red(1); delay_ms(150);
        led_red(0); delay_ms(150);
    }
    delay_ms(400);
}

/* the bolt stays open until '#' is pressed.  Nothing closes it on its own.
   A plain press is used on purpose: it works the same in the simulator and
   on the real keypad, where a long hold can be missed.                   */
static void wait_for_lock_key(void) {
    lcd_line("OPEN", "press # to lock");
    while (keypad_raw() != '#') { }      /* wait for the press  */
    delay_ms(30);
    while (keypad_raw() == '#') { }      /* wait for the release */
    delay_ms(20);
    beep(150, 1200);
}

static void granted(void) {
    lcd_line("ACCESS OK", "rhythm matched");
    led_green(1);
    led_white(1);                    /* inside light on */
    lock_open();
    beep(200, 1500);
    delay_ms(80);
    beep(200, 2000);
    delay_ms(SIGNAL_MS);             /* green on a few seconds, then off */
    led_green(0);
    wait_for_lock_key();             /* white stays on until it is locked */
    lock_close();
    led_white(0);
    lcd_line("LOCKED", "hold # again");
    delay_ms(600);
}

/* ------------------------------- main -------------------------------- */
static uint8_t g_attempts = 0;

/* real lockout: 5 s after the first burst, then 15 s, then 60 s */
static void lockout_wait(void) {
    uint8_t  level = (uint8_t)(g_attempts / MAX_ATTEMPTS);
    uint16_t secs;
    char     buf[17];

    if (level < 1) level = 1;
    if (level > 3) level = 3;
    secs = (level == 1) ? 5 : ((level == 2) ? 15 : 60);

    while (secs > 0) {
        snprintf(buf, sizeof(buf), "wait %u sec", (unsigned)secs);
        lcd_line("LOCKED OUT", buf);
        delay_ms(1000);
        secs--;
    }
}

/* long press '#': change the PIN, but only for someone who knows the
   current one.  Re-enrolling also re-learns the rhythm.                */
static void change_pin(void) {
    entry_t e;

    lcd_line("CHANGE PIN", "current PIN:");
    if (read_entry(&e) != 1) {
        lcd_line("CANCELLED", "");
        delay_ms(500);
        return;
    }
    if (memcmp(e.digits, profile.pin, PIN_LEN) != 0) {
        g_attempts++;
        log_add(1);
        denied("wrong PIN");
        if (g_attempts >= MAX_ATTEMPTS) lockout_wait();
        return;
    }
    lcd_line("RE-ENROLL", "hold on");
    delay_ms(700);
    enroll();
    g_attempts = 0;
}

/* '#' at the entry screen opens this.  His keypad is 4x3, so there are no
   A/B/C/D keys and no reliable long press: one press, then pick.         */
static void menu(void) {
    for (;;) {
        lcd_line("MENU  * =exit", "1=code 2=log");
        char k = wait_key();
        if (k == '1') { change_pin(); return; }
        if (k == '2') { log_view(); return; }
        if (k == '*') return;
    }
}

static void attempt_once(void) {
    entry_t e;
    float   f[N_FEAT];
    char    buf[17];
    uint8_t got, inside, i;

    lcd_line("ENTER PIN #=menu", "PIN:");

    got = read_entry(&e);

    /* '#' pressed before any digit opens the menu */
    if (got == 2) { menu(); return; }

    if (got == 0) {
        lcd_line("CANCELLED", "");
        delay_ms(500);
        return;
    }

    /* duress PIN: opens, looks normal, but sounds the alarm instead of a beep */
    if (memcmp(e.digits, profile.duress, PIN_LEN) == 0) {
        g_attempts = 0;
        log_add(2);
        lcd_line("ACCESS OK", "rhythm matched");
        led_red(1);
        led_white(1);
        lock_open();
        for (i = 0; i < 5; i++) {
            beep(250, 200);
            delay_ms(180);
        }
        led_red(0);                  /* red off after the alarm, door stays open */
        wait_for_lock_key();
        lock_close();
        led_white(0);
        lcd_line("LOCKED", "hold # again");
        delay_ms(600);
        return;
    }

    if (memcmp(e.digits, profile.pin, PIN_LEN) != 0) {
        g_attempts++;
        log_add(1);
        denied("wrong PIN");
    } else {
        features_of(&e, f);
        inside = features_inside(f);
        if (inside >= MATCH_NEEDED) {
            g_attempts = 0;
            log_add(0);
            granted();
            return;
        }
        g_attempts++;
        log_add(1);
        snprintf(buf, sizeof(buf), "rhythm %u/%u",
                 (unsigned)inside, (unsigned)N_FEAT);
        denied(buf);
    }

    if (g_attempts >= MAX_ATTEMPTS) lockout_wait();
}

void setup(void) {
    DDRB |= (1 << PB0);               /* buzzer pin D8 as output */
    leds_init();
    servo_init();
    lock_close();
    keypad_init();
    lcd_init();

    log_load();
    if (profile_load()) {
        lcd_line("HARDENED VAULT", "PIN saved");
        delay_ms(1500);
    } else {
        lcd_line("HARDENED VAULT", "rhythm + PIN");
        delay_ms(1500);
        enroll();
    }

}

void loop(void) {
    attempt_once();
}
