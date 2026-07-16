#pragma once

#include <stdint.h>

/*
 * External strip lightshow module.
 * Maintains an independent lightshow state machine for each of the two external
 * WS2812 strips; each state machine cycles through several lighting patterns and
 * advances its animation on the main-loop tick.
 *
 * Typical usage:
 *   - Button 1 calls lightshow_next_pattern(0) to switch strip 1's pattern;
 *   - Button 2 calls lightshow_next_pattern(1) to switch strip 2's pattern;
 *   - The main loop calls lightshow_tick() once per period to advance and refresh the animation.
 */

/**
 * @brief Lightshow pattern enumeration, i.e. the set of states of each strip's state machine.
 *
 * Each button press advances the corresponding strip to the next pattern in this order, wrapping back to OFF at the end.
 */
typedef enum {
    LIGHT_PATTERN_OFF = 0,   /**< Off. */
    LIGHT_PATTERN_SOLID,     /**< Steady single color. */
    LIGHT_PATTERN_BLINK,     /**< Whole strip blinking. */
    LIGHT_PATTERN_BREATHE,   /**< Breathing fade. */
    LIGHT_PATTERN_RAINBOW,   /**< Flowing rainbow. */
    LIGHT_PATTERN_COUNT      /**< Number of patterns (used for wraparound, not a valid pattern). */
} light_pattern_t;

/**
 * @brief State-driven effect layer enumeration.
 *
 * Independent of the legacy pattern system; set to NONE to fall back to the
 * old pattern behaviour. The main loop maps each FSM state to an effect and
 * calls lightshow_set_effect() every tick.
 */
typedef enum {
    LIGHT_EFFECT_NONE = 0,   /**< Effect layer disabled — use legacy pattern. */
    LIGHT_EFFECT_IDLE,       /**< White solid. */
    LIGHT_EFFECT_RUNNING,    /**< Yellow-green breathing. */
    LIGHT_EFFECT_FINISHED,   /**< Yellow-green fast blink 3 times. */
    LIGHT_EFFECT_ERROR       /**< Orange-red fast blink (continuous). */
} light_effect_t;

/**
 * @brief Initialize the lightshow module and the underlying strip HAL; both strips start from OFF.
 *
 * @return None.
 */
void lightshow_init(void);

/**
 * @brief Advance the specified strip's state machine to the next pattern (the button-triggered function).
 *
 * @param strip Strip index, range 0 to 1.
 * @return None.
 */
void lightshow_next_pattern(uint8_t strip);

/**
 * @brief Return the pattern the specified strip is currently in.
 *
 * @param strip Strip index, range 0 to 1.
 * @return The current pattern; returns LIGHT_PATTERN_OFF if the index is invalid.
 */
light_pattern_t lightshow_get_pattern(uint8_t strip);

/**
 * @brief Set the effect for one strip.
 *
 * Pass LIGHT_EFFECT_NONE to disable the effect layer and restore legacy
 * pattern behaviour. When the same effect is set again the call is ignored
 * so the animation phase is not reset.
 *
 * @param strip  Strip index, range 0 to 1.
 * @param effect The effect to apply (IDLE / RUNNING / FINISHED / ERROR / NONE).
 * @return None.
 */
void lightshow_set_effect(uint8_t strip, light_effect_t effect);

/**
 * @brief Advance the animations of both strips and refresh the output.
 *
 * Must be called at a fixed period (CONTROL_LOOP_MS) from the main loop.
 *
 * @return None.
 */
void lightshow_tick(void);
