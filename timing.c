/********************************************
 *  timing.c
 *  Start/stop sensors + Timer1 timing
 ********************************************/

#include <avr/io.h>
#include <avr/interrupt.h>
#include <stdint.h>

/* same pins as project.c */
#define SENSOR_START_D   PD2    /* start sensor (active-low) */
#define SENSOR_STOP_D    PD3    /* stop sensor (active-low)  */
#define LED_TIMING_D     PD1    /* yellow timing LED         */

/* these globals live in project.c */
extern volatile uint8_t  timing_active;
extern volatile uint8_t  timeout_happened;
extern volatile uint8_t  result_ready;
extern volatile uint16_t timer_ticks;

/* local copies of last sensor states so we can detect edges */
static volatile uint8_t prev_start_blocked = 0;
static volatile uint8_t prev_stop_blocked  = 0;

/* set up Timer1: normal mode, stopped, with overflow interrupt on */
void setup_timer1(void)
{
    TCCR1A = 0x00;
    TCCR1B = 0x00;   /* don’t start it yet */
    TCNT1  = 0;

    /* allow overflow ISR so we can detect timeouts */
    TIMSK1 |= (1 << TOIE1);
}

/* enable pin-change interrupts on the start/stop sensors */
void setup_pcint_portd(void)
{
    /* turn on PCINT group 2 (PORTD) */
    PCICR |= (1 << PCIE2);

    /* watch PD2 (start) and PD3 (stop) */
    PCMSK2 |= (1 << SENSOR_START_D) | (1 << SENSOR_STOP_D);

    /* remember initial sensor states */
    uint8_t pins = PIND;
    prev_start_blocked = ((pins & (1 << SENSOR_START_D)) == 0);
    prev_stop_blocked  = ((pins & (1 << SENSOR_STOP_D))  == 0);
}

/* PCINT2: reacts to changes on the two sensors */
ISR(PCINT2_vect)
{
    /* read current sensor levels (active-low) */
    uint8_t snap          = PIND;
    uint8_t start_blocked = ((snap & (1 << SENSOR_START_D)) == 0);
    uint8_t stop_blocked  = ((snap & (1 << SENSOR_STOP_D))  == 0);

    /* look for 1 → 0 transitions (beam becomes blocked) */
    uint8_t start_fall = (!prev_start_blocked && start_blocked);
    uint8_t stop_fall  = (!prev_stop_blocked  && stop_blocked);

    if (!timing_active) {
        /* not timing yet: look for fresh hit on the start sensor */
        if (start_fall) {
            timing_active    = 1;
            timeout_happened = 0;
            result_ready     = 0;

            /* turn on the yellow timing LED */
            PORTD |= (1 << LED_TIMING_D);

            /* clear counter and start Timer1 with /1024 prescale */
            TCNT1  = 0;
            TCCR1B &= ~((1 << CS12) | (1 << CS11) | (1 << CS10));
            TCCR1B |=  (1 << CS12) | (1 << CS10);
        }
    } else {
        /* already timing: only stop when the stop sensor just got blocked */
        if (stop_fall) {
            timing_active = 0;

            /* stop Timer1 */
            TCCR1B &= ~((1 << CS12) | (1 << CS11) | (1 << CS10));

            /* save the tick count so main() can compute speed */
            timer_ticks  = TCNT1;
            result_ready = 1;

            /* turn off timing LED */
            PORTD &= ~(1 << LED_TIMING_D);
        }
    }

    /* update last-seen states */
    prev_start_blocked = start_blocked;
    prev_stop_blocked  = stop_blocked;
}

/* Timer1 overflow: took too long to hit the stop sensor */
ISR(TIMER1_OVF_vect)
{
    if (timing_active) {
        timing_active    = 0;
        timeout_happened = 1;

        /* stop Timer1 */
        TCCR1B &= ~((1 << CS12) | (1 << CS11) | (1 << CS10));

        /* make sure timing LED is off */
        PORTD &= ~(1 << LED_TIMING_D);
    }
}