/********************************************
 *
 *  name: kaiden ko
 *  email: kjko@usc.edu
 *  section: wednesday 12:30-1:50 pm
 *  assignment: final project
 *
 ********************************************/

#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/delay.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <avr/eeprom.h>

#include "lcd.h"

/* sensor + timing LED pins on port D */
#define SENSOR_START_D   PD2    /* start sensor (active-low) */
#define SENSOR_STOP_D    PD3    /* stop sensor (active-low)  */
#define LED_TIMING_D     PD1    /* yellow “timing” LED       */

#define SENSOR_HOLE_GAP  15

/* each Timer1 tick with /1024 prescale = 64 microseconds */
#define TICK_US          64

/* limit select buttons on port B */
#define BTN_HIGH_LIMIT   PB4    /* pick high limit */
#define BTN_LOW_LIMIT    PB5    /* pick low limit  */

/* rotary encoder pins on port C */
#define ENC_A            PC1
#define ENC_B            PC2

/* RGB LED red/blue pins (common anode LED) */
#define LED_RED_PC       PC4
#define LED_BLUE_PC      PC5

/* servo signal pin (OC2A on PB3) */
#define SERVO_PIN        PB3

/* EEPROM locations for saved limits */
#define EE_LOW_LIMIT_ADDR   ((void *)0)
#define EE_HIGH_LIMIT_ADDR  ((void *)1)

/*
 * Servo pulse bounds in OCR2A counts for Timer2 Fast PWM (/1024)
 * pulse width ≈ (OCR2A + 1) * 64us
 * these values are picked to be close to ~0.8ms and ~2.3ms
 */
#define SERVO_MIN_OCR   12   /* narrow pulse (right end of dial)  */
#define SERVO_MAX_OCR   35   /* wide pulse   (left end of dial)   */


void setup_timer1(void);
void setup_pcint_portd(void);
void setup_buttons_and_encoder(void);
void load_limits_from_eeprom(void);

void  update_speed_limit_display(void);             
static void update_speed_leds(uint16_t speed, uint8_t have_speed_flag);

/* buzzer helpers */
static void buzzer_start_alert(void);
static void buzzer_set_tone(uint16_t freq);

/* servo helpers */
static void servo_init(void);
static void servo_update_from_speed(uint16_t speed_cm_per_s);

/* timing state */
volatile uint8_t  timing_active     = 0;
volatile uint8_t  timeout_happened  = 0;
volatile uint8_t  result_ready      = 0;
volatile uint16_t timer_ticks       = 0;

/* speed limit state */
volatile uint8_t speed_mode = 0;     /* 0 = editing low limit, 1 = editing high */
volatile uint8_t low_limit  = 10;    /* default low limit in cm/s  */
volatile uint8_t high_limit = 100;   /* default high limit in cm/s */

/* rotary encoder state */
volatile uint8_t enc_last_state = 0;
volatile uint8_t last_portb     = 0;

/* last 3 integer speeds for buzzer logic */
volatile uint8_t last_speeds[3] = {0, 0, 0};
volatile uint8_t num_speeds     = 0;

/* buzzer state (Timer0) */
static const uint16_t buzzer_freqs[4] = {250, 500, 300, 600};
volatile uint8_t  buzzer_active       = 0;
volatile uint8_t  buzzer_tone_index   = 0;
volatile uint16_t buzzer_toggle_count = 0;
volatile uint16_t buzzer_toggle_limit = 0;

/* have we measured at least one speed yet */
volatile uint8_t have_speed = 0;

int main(void)
{
    /* set up LCD */
    lcd_init();
    lcd_writecommand(1);

    /* quick splash screen */
    lcd_moveto(0, 1);
    lcd_stringout("final project");
    lcd_moveto(1, 3);
    lcd_stringout("kaiden ko");
    _delay_ms(2000);
    lcd_writecommand(1);

    /* timing LED as output, sensors as inputs with pull-ups */
    DDRD  |=  (1 << LED_TIMING_D);
    PORTD &= ~(1 << LED_TIMING_D);

    DDRD  &= ~((1 << SENSOR_START_D) | (1 << SENSOR_STOP_D));
    PORTD |=  (1 << SENSOR_START_D) | (1 << SENSOR_STOP_D);

    /* RGB LED pins as outputs, default green  */
    DDRC  |= (1 << LED_RED_PC) | (1 << LED_BLUE_PC);
    PORTC |= (1 << LED_RED_PC) | (1 << LED_BLUE_PC);

    /* buzzer pin as output, start off */
    DDRC  |= (1 << PC3);
    PORTC &= ~(1 << PC3);

    /* buttons + encoder + their interrupts */
    setup_buttons_and_encoder();

    /* pull limits from EEPROM or use defaults */
    load_limits_from_eeprom();

    /* timer1 + pin change interrupts for the sensors */
    setup_timer1();
    setup_pcint_portd();

    /* set up servo and point to 0 cm/s to start */
    servo_init();
    servo_update_from_speed(0);

    /* show limits line once at startup */
    update_speed_limit_display();
    update_speed_leds(0, 0);

    /* turn on global interrupts */
    sei();

    char line[17];

    while (1) {

        /* if we hit max time, show message */
        if (timeout_happened) {
            timeout_happened = 0;

            lcd_writecommand(1);
            lcd_moveto(0, 0);
            lcd_stringout("Max time expired");

            /* still show limits + selected mode on line 2 */
            update_speed_limit_display();
        }

        /* got a finished timing result */
        if (result_ready) {
            result_ready = 0;

            /* grab tick count once */
            uint16_t ticks = timer_ticks;

            /* ticks -> microseconds -> milliseconds */
            uint32_t elapsed_us = (uint32_t)ticks * TICK_US;
            uint16_t elapsed_ms = (uint16_t)(elapsed_us / 1000);

            /* distance in 0.001 cm units */
            uint32_t distance_x1000 = (uint32_t)SENSOR_HOLE_GAP * 254;

            /* speed in tenths of cm/s */
            uint32_t speed_x10 = 0;
            if (elapsed_ms > 0) {
                uint32_t num = distance_x1000 * 10UL;      /* extra x10 for one decimal place */
                speed_x10 = (num + elapsed_ms / 2) / elapsed_ms;  /*  rounding */
            }
            uint16_t speed_int = speed_x10 / 10;
            uint16_t speed_dec = speed_x10 % 10;

            /* shift in this speed to history (for buzzer) */
            last_speeds[0] = last_speeds[1];
            last_speeds[1] = last_speeds[2];
            last_speeds[2] = (uint8_t)(speed_int & 0xFF);
            if (num_speeds < 3) {
                num_speeds++;
            }

            have_speed = 1;
            update_speed_leds(speed_int, have_speed);

            /* move servo to match this speed (clamped 0–100) */
            servo_update_from_speed(speed_int);

            /* check last 3 speeds for all-above/all-below case */
            if (num_speeds == 3 && !buzzer_active) {
                uint8_t s0 = last_speeds[0];
                uint8_t s1 = last_speeds[1];
                uint8_t s2 = last_speeds[2];

                uint8_t all_above = (s0 > high_limit) && (s1 > high_limit) && (s2 > high_limit);
                uint8_t all_below = (s0 < low_limit)  && (s1 < low_limit)  && (s2 < low_limit);

                if (all_above || all_below) {
                    buzzer_start_alert();
                }
            }

            /* first line: "<time>ms = <speed>" */
            lcd_writecommand(1);
            lcd_moveto(0, 0);
            snprintf(line, 17, "%4ums = %2u.%1u",
                     elapsed_ms, (unsigned)speed_int, (unsigned)speed_dec);
            lcd_stringout(line);

            /* second line: limits + low/high marker */
            update_speed_limit_display();
        }
    }

    return 0;
}

/* read limits from EEPROM and fall back to defaults if needed */
void load_limits_from_eeprom(void)
{
    uint8_t ee_low  = eeprom_read_byte(EE_LOW_LIMIT_ADDR);
    uint8_t ee_high = eeprom_read_byte(EE_HIGH_LIMIT_ADDR);

    /* low limit: keep it in [1,99], otherwise use 10 */
    if (ee_low >= 1 && ee_low <= 99) {
        low_limit = ee_low;
    } else {
        low_limit = 10;
    }

    /* high limit: keep it in [1,99], otherwise use 90 */
    if (ee_high >= 1 && ee_high <= 99) {
        high_limit = ee_high;
    } else {
        high_limit = 90;
    }

    /* if EEPROM combo is bad, reset to a sane pair */
    if (low_limit > high_limit) {
        low_limit  = 10;
        high_limit = 90;
    }
}

/* second LCD line: show limits and which one we’re editing */
void update_speed_limit_display(void)
{
    char buf[17];

    lcd_moveto(1, 0);

    if (speed_mode == 0) {
        /* editing low limit */
        snprintf(buf, sizeof(buf), ">Low=%2u High=%2u", low_limit, high_limit);
    } else {
        /* editing high limit */
        snprintf(buf, sizeof(buf), " Low=%2u >High=%2u", low_limit, high_limit);
    }

    lcd_stringout(buf);
}

/* pick LED color based on how speed compares to limits */
static void update_speed_leds(uint16_t speed, uint8_t have_speed_flag)
{
    if (!have_speed_flag) {
        /* no speed yet → green */
        PORTC |= (1 << LED_RED_PC);
        PORTC |= (1 << LED_BLUE_PC);
        return;
    }

    if (speed > high_limit) {
        /* too fast → red */
        PORTC &= ~(1 << LED_RED_PC);
        PORTC |=  (1 << LED_BLUE_PC);
    } else if (speed < low_limit) {
        /* too slow → blue */
        PORTC |=  (1 << LED_RED_PC);
        PORTC &= ~(1 << LED_BLUE_PC);
    } else {
        /* in range → green */
        PORTC |= (1 << LED_RED_PC);
        PORTC |= (1 << LED_BLUE_PC);
    }
}

/* set up Timer2 to drive the servo on PB3 */
static void servo_init(void)
{
    /* OC2A output pin */
    DDRB |= (1 << SERVO_PIN);

    /* Fast PWM on Timer2, non-inverting, /1024 prescale */
    TCCR2A = 0;
    TCCR2B = 0;

    /* Fast PWM, TOP = 0xFF */
    TCCR2A |= (1 << WGM20) | (1 << WGM21);
    /* clear OC2A on compare, set at bottom */
    TCCR2A |= (1 << COM2A1);

    /* prescaler = 1024 */
    TCCR2B |= (1 << CS22) | (1 << CS21) | (1 << CS20);

    /* start pointing to “0 cm/s” */
    OCR2A = SERVO_MAX_OCR;
}

/* map speed 0–100 to servo position */
static void servo_update_from_speed(uint16_t speed_cm_per_s)
{
    uint16_t s = speed_cm_per_s;
    if (s > 100) {
        s = 100;
    }

    /* 0 → left (max pulse), 100 → right (min pulse) */
    uint16_t diff = (uint16_t)SERVO_MAX_OCR - (uint16_t)SERVO_MIN_OCR;
    uint16_t ocr  = (uint16_t)SERVO_MAX_OCR - (diff * s) / 100;

    if (ocr < SERVO_MIN_OCR) ocr = SERVO_MIN_OCR;
    if (ocr > SERVO_MAX_OCR) ocr = SERVO_MAX_OCR;

    OCR2A = (uint8_t)ocr;
}

/* kick off a 4-tone alert using Timer0 + buzzer */
static void buzzer_start_alert(void)
{
    buzzer_active       = 1;
    buzzer_tone_index   = 0;
    buzzer_toggle_count = 0;

    buzzer_set_tone(buzzer_freqs[buzzer_tone_index]);

    /* Timer0 CTC, OCR0A top, /256 prescale */
    TCCR0A = 0;
    TCCR0B = 0;
    TCCR0A |= (1 << WGM01);
    TCCR0B |= (1 << CS02);

    /* enable compare A interrupt */
    TIMSK0 |= (1 << OCIE0A);
}

/* set up one tone: frequency + how long to toggle */
static void buzzer_set_tone(uint16_t freq)
{
    if (freq == 0) freq = 100;

    /* want interrupt rate ~ 2 * freq (since we toggle each ISR) */
    uint16_t ocr = 31250U / freq;
    if (ocr > 0) {
        ocr -= 1;
    }
    if (ocr > 255) {
        ocr = 255;
    }
    OCR0A = (uint8_t)ocr;

    /* about 1/4 second worth of toggles */
    uint16_t toggles = freq / 2;
    if (toggles == 0) toggles = 1;
    buzzer_toggle_limit = toggles;
    buzzer_toggle_count = 0;
}

/* Timer0 ISR: actually wiggles the buzzer line */
ISR(TIMER0_COMPA_vect)
{
    if (!buzzer_active) {
        /* safety: turn everything off if somehow still interrupting */
        TCCR0B &= ~((1 << CS02) | (1 << CS01) | (1 << CS00));
        TIMSK0 &= ~(1 << OCIE0A);
        PORTC  &= ~(1 << PC3);
        return;
    }

    /* flip buzzer pin */
    PORTC ^= (1 << PC3);

    buzzer_toggle_count++;
    if (buzzer_toggle_count >= buzzer_toggle_limit) {
        buzzer_tone_index++;
        if (buzzer_tone_index >= 4) {
            /* finished all 4 tones */
            buzzer_active = 0;

            /* stop Timer0 */
            TCCR0B &= ~((1 << CS02) | (1 << CS01) | (1 << CS00));
            TIMSK0 &= ~(1 << OCIE0A);

            /* make sure buzzer sits low */
            PORTC &= ~(1 << PC3);
        } else {
            /* move on to next tone */
            buzzer_set_tone(buzzer_freqs[buzzer_tone_index]);
        }
    }
}