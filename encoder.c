/********************************************
 *  encoder.c
 *  Rotary encoder + limit select buttons
 ********************************************/

#include <avr/io.h>
#include <avr/interrupt.h>
#include <stdint.h>
#include <avr/eeprom.h>

/* same pin assignments as in project.c */
#define BTN_HIGH_LIMIT   PB4    /* choose high limit */
#define BTN_LOW_LIMIT    PB5    /* choose low limit  */

#define ENC_A            PC1    /* encoder A phase */
#define ENC_B            PC2    /* encoder B phase */

/* EEPROM locations */
#define EE_LOW_LIMIT_ADDR   ((void *)0)
#define EE_HIGH_LIMIT_ADDR  ((void *)1)

/* globals that actually live in project.c */
extern volatile uint8_t speed_mode;     /* 0 = editing low, 1 = editing high */
extern volatile uint8_t low_limit;      /* low speed limit in cm/s  */
extern volatile uint8_t high_limit;     /* high speed limit in cm/s */
extern volatile uint8_t enc_last_state; /* last encoder A/B state   */
extern volatile uint8_t last_portb;     /* last snapshot of PINB    */


void update_speed_limit_display(void);

static void setup_pcint_portb(void);
static void setup_pcint_portc(void);
static void apply_encoder_step(int8_t step);

/* set up buttons and encoder pins + their interrupts */
void setup_buttons_and_encoder(void)
{
    /* buttons as inputs with pull-ups */
    DDRB  &= ~((1 << BTN_HIGH_LIMIT) | (1 << BTN_LOW_LIMIT));
    PORTB |=  (1 << BTN_HIGH_LIMIT) | (1 << BTN_LOW_LIMIT);

    /* encoder as inputs with pull-ups */
    DDRC  &= ~((1 << ENC_A) | (1 << ENC_B));
    PORTC |=  (1 << ENC_A) | (1 << ENC_B);

    /* enable pin-change interrupts for these pins */
    setup_pcint_portb();
    setup_pcint_portc();

    /* remember starting encoder state */
    uint8_t pins = PINC;
    enc_last_state = ((pins >> ENC_A) & 0x01) << 1 |
                     ((pins >> ENC_B) & 0x01);

    /* remember starting button state */
    last_portb = PINB;
}

/* turn on pin-change interrupts for PB4/PB5 */
static void setup_pcint_portb(void)
{
    /* enable PCINT group 0 (PORTB) */
    PCICR  |= (1 << PCIE0);

    /* watch PB4 and PB5 */
    PCMSK0 |= (1 << BTN_HIGH_LIMIT) | (1 << BTN_LOW_LIMIT);
}

/* turn on pin-change interrupts for PC1/PC2 (encoder) */
static void setup_pcint_portc(void)
{
    /* enable PCINT group 1 (PORTC) */
    PCICR  |= (1 << PCIE1);

    /* watch PC1 and PC2 */
    PCMSK1 |= (1 << ENC_A) | (1 << ENC_B);
}

/* PCINT0: buttons changed (PB4/PB5) */
ISR(PCINT0_vect)
{
    uint8_t pins = PINB;

    /* buttons are active-low */
    uint8_t high_pressed = ((pins & (1 << BTN_HIGH_LIMIT)) == 0);
    uint8_t low_pressed  = ((pins & (1 << BTN_LOW_LIMIT))  == 0);

    /* if high button is pressed, switch to editing high limit */
    if (high_pressed) {
        speed_mode = 1;
        update_speed_limit_display();
    }

    /* if low button is pressed, switch to editing low limit */
    if (low_pressed) {
        speed_mode = 0;
        update_speed_limit_display();
    }

    last_portb = pins;
}

/* adjust low or high limit by one encoder step */
static void apply_encoder_step(int8_t step)
{
    if (step == 0) return;

    if (speed_mode == 0) {
        /* editing low limit */
        int16_t new_low = (int16_t)low_limit + step;

        if (new_low < 1)   new_low = 1;
        if (new_low > 99)  new_low = 99;
        if (new_low > high_limit) {
            new_low = high_limit;
        }

        low_limit = (uint8_t)new_low;
        eeprom_update_byte(EE_LOW_LIMIT_ADDR, low_limit);
    } else {
        /* editing high limit */
        int16_t new_high = (int16_t)high_limit + step;

        if (new_high < 1)   new_high = 1;
        if (new_high > 99)  new_high = 99;
        if (new_high < low_limit) {
            new_high = low_limit;
        }

        high_limit = (uint8_t)new_high;
        eeprom_update_byte(EE_HIGH_LIMIT_ADDR, high_limit);
    }

    /* refresh the "Low/High" line on the LCD */
    update_speed_limit_display();
}

/* PCINT1: encoder A/B changed (PC1/PC2) */
ISR(PCINT1_vect)
{
    uint8_t pins = PINC;
    uint8_t a = (pins >> ENC_A) & 0x01;
    uint8_t b = (pins >> ENC_B) & 0x01;

    uint8_t new_state = (a << 1) | b;

    /* quick lookup table for valid transitions */
    static const int8_t table[4][4] = {
        /* new: 00   01   10   11  */
        /* 00 */ {  0,  +1,  -1,   0 },
        /* 01 */ { -1,   0,   0,  +1 },
        /* 10 */ { +1,   0,   0,  -1 },
        /* 11 */ {  0,  -1,  +1,   0 }
    };

    int8_t step = table[enc_last_state][new_state];
    enc_last_state = new_state;

    /* step will be +1, -1, or 0 depending on rotation */
    apply_encoder_step(step);
}