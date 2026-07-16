#include "lightshow.h"
#include "hal_strip.h"
#include <stdbool.h>

/*
 * Animation timing parameters (the main loop calls lightshow_tick once every
 * CONTROL_LOOP_MS = 10 ms).
 */
#define BLINK_PERIOD_TICKS      100   /**< Full blink period, about 1000 ms (half on, half off). */
#define BREATHE_PERIOD_TICKS    200   /**< Full breathe period, about 2000 ms. */
#define RAINBOW_HUE_STEP        2     /**< Rainbow hue step per tick (on the 0~255 ring). */

/* ---- State-effect layer timing (1 tick = CONTROL_LOOP_MS = 10 ms) ---- */
#define YELLOWGREEN_R           220   /**< Brand yellow-green red component. */
#define YELLOWGREEN_G           255   /**< Brand yellow-green green component. */
#define YELLOWGREEN_B           3     /**< Brand yellow-green blue component. */
#define ORANGE_R                255   /**< Orange-red red component (error colour). */
#define ORANGE_G                60    /**< Orange-red green component (error colour). */
#define ORANGE_B                0     /**< Orange-red blue component (error colour). */
#define IDLE_WHITE              255   /**< Idle white brightness (0~255, adjustable). */
#define FINISH_ON_TICKS         10    /**< Finished blink: 100 ms on / 100 ms off. */
#define ERROR_ON_TICKS          25    /**< Error blink: 250 ms on / 250 ms off. */

/** @brief Runtime state of a single strip's state machine. */
typedef struct {
    light_pattern_t  pattern;   /**< Current pattern (state-machine state). */
    uint32_t         phase;     /**< Tick count since entering the current pattern. */
    bool             dirty;     /**< Pattern just switched, needs one forced refresh. */
    light_effect_t   effect;    /**< Current effect layer state. */
} strip_state_t;

/** @brief State-machine instance for each of the two strips. */
static strip_state_t s_state[HAL_STRIP_COUNT];

/**
 * @brief Base color used by each strip in single-color patterns (SOLID/BLINK/BREATHE).
 *
 * The two strips use different base colors for easy distinction: strip 1 green, strip 2 blue.
 */
static const struct { uint8_t r, g, b; } s_base_color[HAL_STRIP_COUNT] = {
    { 0,   200, 0   },   /* Strip 1: green */
    { 0,   0,   200 },   /* Strip 2: blue */
};

/**
 * @brief HSV to RGB (each component 0~255), used by the rainbow pattern.
 *
 * @param h Hue, 0~255 corresponding to 0~360 degrees.
 * @param s Saturation, 0~255.
 * @param v Value, 0~255.
 * @param r Pointer to the output red component.
 * @param g Pointer to the output green component.
 * @param b Pointer to the output blue component.
 * @return None.
 */
static void hsv_to_rgb(uint8_t h, uint8_t s, uint8_t v,
                       uint8_t *r, uint8_t *g, uint8_t *b)
{
    uint8_t region = h / 43;            /* 6 regions, each spanning about 43. */
    uint8_t rem    = (h - region * 43) * 6;
    uint8_t p = (uint16_t)v * (255 - s) / 255;
    uint8_t q = (uint16_t)v * (255 - ((uint16_t)s * rem) / 255) / 255;
    uint8_t t = (uint16_t)v * (255 - ((uint16_t)s * (255 - rem)) / 255) / 255;

    switch (region) {
        case 0:  *r = v; *g = t; *b = p; break;
        case 1:  *r = q; *g = v; *b = p; break;
        case 2:  *r = p; *g = v; *b = t; break;
        case 3:  *r = p; *g = q; *b = v; break;
        case 4:  *r = t; *g = p; *b = v; break;
        default: *r = v; *g = p; *b = q; break;
    }
}

/**
 * @brief Render one frame for the current effect (state-effect layer,
 *        independent of the legacy pattern system).
 *
 * @param strip Strip index.
 * @return None.
 */
static void render_effect(uint8_t strip)
{
    strip_state_t *st = &s_state[strip];

    switch (st->effect) {
        case LIGHT_EFFECT_IDLE:{
            hal_strip_fill(strip, IDLE_WHITE, IDLE_WHITE, IDLE_WHITE);
            break;
        }

        case LIGHT_EFFECT_RUNNING: {
            /* Triangle-wave brightness 30% → 100% → 30%, one cycle = 2 s. */
            uint32_t p    = st->phase % BREATHE_PERIOD_TICKS;
            uint32_t half = BREATHE_PERIOD_TICKS / 2;
            uint32_t ramp = (p < half) ? (p * 100 / half)
                                       : ((BREATHE_PERIOD_TICKS - p) * 100 / half); /* 0~100 */
            uint32_t pct  = 30 + ramp * 70 / 100;   /* 30~100 */
            hal_strip_fill(strip, (uint16_t)YELLOWGREEN_R * pct / 100,
                                  (uint16_t)YELLOWGREEN_G * pct / 100,
                                  (uint16_t)YELLOWGREEN_B * pct / 100);
            break;
        }

        case LIGHT_EFFECT_FINISHED: {
            bool on = ((st->phase / FINISH_ON_TICKS) % 2) == 0;
            hal_strip_fill(strip, on ? YELLOWGREEN_R : 0, on ? YELLOWGREEN_G : 0, on ? YELLOWGREEN_B : 0);
            break;
        }

        case LIGHT_EFFECT_ERROR: {
            bool on = ((st->phase / ERROR_ON_TICKS) % 2) == 0;
            hal_strip_fill(strip, on ? ORANGE_R : 0, on ? ORANGE_G : 0, on ? ORANGE_B : 0);
            break;
        }

        default:
            hal_strip_clear(strip);
            break;
    }

    hal_strip_refresh(strip);
}

/**
 * @brief Render one frame of a single strip based on the current pattern and phase, then refresh the output.
 *
 * @param strip Strip index.
 * @return None.
 */
static void render_strip(uint8_t strip)
{
    strip_state_t *st = &s_state[strip];

    /* Effect layer takes priority: when an effect is set the legacy
     * pattern is ignored. */
    if (st->effect != LIGHT_EFFECT_NONE) {
        render_effect(strip);
        return;
    }

    uint16_t count = hal_strip_led_count(strip);

    switch (st->pattern) {
        case LIGHT_PATTERN_OFF:
            hal_strip_clear(strip);
            return;

        case LIGHT_PATTERN_SOLID:
            hal_strip_fill(strip, s_base_color[strip].r,
                                  s_base_color[strip].g,
                                  s_base_color[strip].b);
            break;

        case LIGHT_PATTERN_BLINK: {
            bool on = (st->phase % BLINK_PERIOD_TICKS) < (BLINK_PERIOD_TICKS / 2);
            if (on) {
                hal_strip_fill(strip, s_base_color[strip].r,
                                      s_base_color[strip].g,
                                      s_base_color[strip].b);
            } else {
                hal_strip_fill(strip, 0, 0, 0);
            }
            break;
        }

        case LIGHT_PATTERN_BREATHE: {
            /* Triangle-wave brightness: 0 -> 255 -> 0 over one breathe period. */
            uint32_t p = st->phase % BREATHE_PERIOD_TICKS;
            uint32_t half = BREATHE_PERIOD_TICKS / 2;
            uint32_t level = (p < half) ? (p * 255 / half)
                                        : ((BREATHE_PERIOD_TICKS - p) * 255 / half);
            uint8_t r = (uint16_t)s_base_color[strip].r * level / 255;
            uint8_t g = (uint16_t)s_base_color[strip].g * level / 255;
            uint8_t b = (uint16_t)s_base_color[strip].b * level / 255;
            hal_strip_fill(strip, r, g, b);
            break;
        }

        case LIGHT_PATTERN_RAINBOW: {
            uint8_t base_hue = (uint8_t)(st->phase * RAINBOW_HUE_STEP);
            for (uint16_t i = 0; i < count; i++) {
                uint8_t hue = base_hue + (uint8_t)(i * 256 / count);
                uint8_t r, g, b;
                hsv_to_rgb(hue, 255, 200, &r, &g, &b);
                hal_strip_set_pixel(strip, i, r, g, b);
            }
            break;
        }

        default:
            hal_strip_clear(strip);
            return;
    }

    hal_strip_refresh(strip);
}

/**
 * @brief Determine whether a pattern is a per-frame animation (needs refresh every tick).
 *
 * @param pattern The pattern.
 * @return true for animated patterns; false for static patterns (OFF/SOLID).
 */
static bool pattern_is_animated(light_pattern_t pattern)
{
    return pattern == LIGHT_PATTERN_BLINK ||
           pattern == LIGHT_PATTERN_BREATHE ||
           pattern == LIGHT_PATTERN_RAINBOW;
}

/**
 * @brief Initialize the lightshow module and the underlying strip HAL; both strips start from OFF.
 *
 * @return None.
 */
void lightshow_init(void)
{
    hal_strip_init();
    for (int i = 0; i < HAL_STRIP_COUNT; i++) {
        s_state[i].pattern = LIGHT_PATTERN_OFF;
        s_state[i].phase   = 0;
        s_state[i].dirty   = true;
        s_state[i].effect  = LIGHT_EFFECT_NONE;
    }
}

/**
 * @brief Advance the specified strip's state machine to the next pattern.
 *
 * @param strip Strip index, range 0 to 1.
 * @return None.
 */
void lightshow_next_pattern(uint8_t strip)
{
    if (strip >= HAL_STRIP_COUNT) {
        return;
    }
    s_state[strip].pattern = (light_pattern_t)((s_state[strip].pattern + 1) % LIGHT_PATTERN_COUNT);
    s_state[strip].phase   = 0;
    s_state[strip].dirty   = true;
}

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
void lightshow_set_effect(uint8_t strip, light_effect_t effect)
{
    if (strip >= HAL_STRIP_COUNT) {
        return;
    }
    if (s_state[strip].effect == effect) {
        return;                 /* No change — keep animation phase so it is not reset */
    }
    s_state[strip].effect = effect;
    s_state[strip].phase  = 0;
    s_state[strip].dirty  = true;
}

/**
 * @brief Return the pattern the specified strip is currently in.
 *
 * @param strip Strip index, range 0 to 1.
 * @return The current pattern; returns LIGHT_PATTERN_OFF if the index is invalid.
 */
light_pattern_t lightshow_get_pattern(uint8_t strip)
{
    if (strip >= HAL_STRIP_COUNT) {
        return LIGHT_PATTERN_OFF;
    }
    return s_state[strip].pattern;
}

/**
 * @brief Advance the animations of both strips and refresh the output.
 *
 * Static patterns (OFF/SOLID) are refreshed only once after a switch; animated patterns refresh every tick.
 *
 * @return None.
 */
void lightshow_tick(void)
{
    for (uint8_t i = 0; i < HAL_STRIP_COUNT; i++) {
        strip_state_t *st = &s_state[i];

        bool animated = (st->effect != LIGHT_EFFECT_NONE)
                            ? (st->effect != LIGHT_EFFECT_IDLE)   /* IDLE is static; all other effects are animated */
                            : pattern_is_animated(st->pattern);
        if (st->dirty || animated) {
            render_strip(i);
            st->dirty = false;
        }

        st->phase++;
    }
}
