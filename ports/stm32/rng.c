/*
 * This file is part of the MicroPython project, http://micropython.org/
 *
 * The MIT License (MIT)
 *
 * Copyright (c) 2013-2018 Damien P. George
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "py/mphal.h"
#include "py/runtime.h"
#include "rtc.h"
#include "rng.h"

#if MICROPY_HW_ENABLE_RNG

#define RNG_TIMEOUT_MS (10)
// A seed error that persists across restarts means a faulty noise source.
#define RNG_SEED_ERROR_RESTARTS (3)
#define RNG_SR_SEED_ERROR (RNG_SR_SECS | RNG_SR_SEIS)

// Continuous test required by the reference manual: the first word after
// enabling is kept only for comparison, and two equal consecutive words
// mean the generator has failed.
static bool rng_have_previous;
static uint32_t rng_previous;

static void rng_enable(void) {
    #if defined(STM32H7)
    // Set RNG Clock source
    __HAL_RCC_PLLCLKOUT_ENABLE(RCC_PLL1_DIVQ);
    __HAL_RCC_RNG_CONFIG(RCC_RNGCLKSOURCE_PLL);
    #endif
    __HAL_RCC_RNG_CLK_ENABLE();
    RNG->CR |= RNG_CR_RNGEN;
    rng_have_previous = false;
}

static uint32_t rng_wait(void) {
    // A new word takes on the order of 10us.
    uint32_t start = HAL_GetTick();
    for (;;) {
        uint32_t status = RNG->SR;
        if (status & (RNG_SR_DRDY | RNG_SR_SEED_ERROR | RNG_SR_CECS)) {
            return status;
        }
        if (HAL_GetTick() - start >= RNG_TIMEOUT_MS) {
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("RNG failed"));
        }
    }
}

// Return one hardware random word, or raise OSError. The data register is
// never returned while a seed or clock error is reported, as the reference
// manual requires. A seed error restarts the generator, a clock error fails.
uint32_t rng_get(void) {
    if (!(RNG->CR & RNG_CR_RNGEN)) {
        rng_enable();
    }
    unsigned int restarts = 0;
    for (;;) {
        uint32_t status = rng_wait();
        uint32_t value = RNG->DR;
        // An error raised while the word was read also invalidates it.
        status |= RNG->SR;
        if (status & RNG_SR_CECS) {
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("RNG clock error"));
        }
        if (status & RNG_SR_SEED_ERROR) {
            if (restarts++ == RNG_SEED_ERROR_RESTARTS) {
                mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("RNG seed error"));
            }
            // SEIS is cleared by writing 0; writing 1 leaves CEIS unchanged.
            RNG->SR = ~RNG_SR_SEIS;
            RNG->CR &= ~RNG_CR_RNGEN;
            rng_enable();
            continue;
        }
        if (!rng_have_previous) {
            rng_previous = value;
            rng_have_previous = true;
            continue;
        }
        if (value == rng_previous) {
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("RNG repeated output"));
        }
        rng_previous = value;
        return value;
    }
}

// Return a 30-bit hardware generated random number.
static mp_obj_t pyb_rng_get(void) {
    return mp_obj_new_int(rng_get() >> 2);
}
MP_DEFINE_CONST_FUN_OBJ_0(pyb_rng_get_obj, pyb_rng_get);

#else // MICROPY_HW_ENABLE_RNG

// For MCUs that don't have an RNG we still need to provide a rng_get() function,
// eg for lwIP and random.seed().  A pseudo-RNG is not really ideal but we go with
// it for now, seeding with numbers which will be somewhat different each time.  We
// don't want to use random's pRNG because then the user won't see a reproducible
// random stream.

// Yasmarang random number generator by Ilya Levin
// http://www.literatecode.com/yasmarang
static uint32_t pyb_rng_yasmarang(void) {
    static bool seeded = false;
    static uint32_t pad = 0, n = 0, d = 0;
    static uint8_t dat = 0;

    if (!seeded) {
        seeded = true;
        rtc_init_finalise();
        pad = *(uint32_t *)MP_HAL_UNIQUE_ID_ADDRESS ^ SysTick->VAL;
        n = RTC->TR;
        d = RTC->SSR;
    }

    pad += dat + d * n;
    pad = (pad << 3) + (pad >> 29);
    n = pad | 2;
    d ^= (pad << 31) + (pad >> 1);
    dat ^= (char)pad ^ (d >> 8) ^ 1;

    return pad ^ (d << 5) ^ (pad >> 18) ^ (dat << 1);
}

uint32_t rng_get(void) {
    return pyb_rng_yasmarang();
}

#endif // MICROPY_HW_ENABLE_RNG
