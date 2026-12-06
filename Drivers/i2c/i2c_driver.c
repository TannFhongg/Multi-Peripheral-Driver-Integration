#include "i2c_driver.h"

#define I2C1_BASE           0x40005400UL
#define I2C_CR1             (*(volatile uint32_t *)(I2C1_BASE + 0x00))
#define I2C_CR2             (*(volatile uint32_t *)(I2C1_BASE + 0x04))
#define I2C_OAR1            (*(volatile uint32_t *)(I2C1_BASE + 0x08))
#define I2C_DR              (*(volatile uint32_t *)(I2C1_BASE + 0x10))
#define I2C_SR1             (*(volatile uint32_t *)(I2C1_BASE + 0x14))
#define I2C_SR2             (*(volatile uint32_t *)(I2C1_BASE + 0x18))
#define I2C_CCR             (*(volatile uint32_t *)(I2C1_BASE + 0x1C))
#define I2C_TRISE           (*(volatile uint32_t *)(I2C1_BASE + 0x20))

#define CR1_PE              (1UL << 0)
#define CR1_START           (1UL << 8)
#define CR1_STOP            (1UL << 9)
#define CR1_ACK             (1UL << 10)
#define CR1_POS             (1UL << 11)
#define CR1_PEC             (1UL << 12)
#define CR1_REQUESTS        (CR1_START | CR1_STOP | CR1_PEC)

#define SR1_SB              (1UL << 0)
#define SR1_ADDR            (1UL << 1)
#define SR1_BTF             (1UL << 2)
#define SR1_RXNE            (1UL << 6)
#define SR1_TXE             (1UL << 7)
#define SR1_BERR            (1UL << 8)
#define SR1_ARLO            (1UL << 9)
#define SR1_AF              (1UL << 10)
#define SR1_OVR             (1UL << 11)
#define SR1_PECERR          (1UL << 12)
#define SR1_TIMEOUT         (1UL << 14)
#define SR1_SMBALERT        (1UL << 15)
#define SR1_ERRORS          (SR1_BERR | SR1_ARLO | SR1_AF | SR1_OVR | \
                             SR1_PECERR | SR1_TIMEOUT | SR1_SMBALERT)
#define SR1_FATAL           (SR1_ERRORS & ~SR1_BERR)
#define SR2_MSL             (1UL << 0)
#define SR2_BUSY            (1UL << 1)

#define PCLK1_MHZ           42UL
#define STANDARD_CCR        210UL
#define STANDARD_TRISE      43UL
#define TIMEOUT             50000UL

/* These SR1 error flags are write-zero-to-clear. BERR can be spurious in
 * controller mode (ES0182); clear it without aborting an otherwise good byte. */
static void clear_errors(uint32_t errors)
{
    /* Write one to every other W0C error bit; keep reserved bits zero. */
    I2C_SR1 = SR1_ERRORS & ~errors;
}

static uint8_t wait_sr1(uint32_t flag)
{
    uint32_t timeout = TIMEOUT;

    do {
        uint32_t sr1 = I2C_SR1;
        if (sr1 & SR1_BERR) {
            clear_errors(SR1_BERR);
        }
        if (sr1 & SR1_FATAL) {
            clear_errors(sr1 & SR1_FATAL);
            return I2C_ERROR;
        }
        if (sr1 & flag) {
            return I2C_OK;
        }
    } while (--timeout != 0UL);

    return I2C_ERROR;
}

static uint8_t wait_requests_clear(void)
{
    uint32_t timeout = TIMEOUT;
    do {
        if ((I2C_CR1 & CR1_REQUESTS) == 0UL) {
            return I2C_OK;
        }
    } while (--timeout != 0UL);
    return I2C_ERROR;
}

static uint8_t wait_bus_idle(void)
{
    uint32_t timeout = TIMEOUT;
    do {
        if ((I2C_SR2 & SR2_BUSY) == 0UL) {
            return I2C_OK;
        }
    } while (--timeout != 0UL);
    return I2C_ERROR;
}

static uint8_t begin_transaction(void)
{
    uint32_t errors;

    if (wait_requests_clear() != I2C_OK || wait_bus_idle() != I2C_OK) {
        return I2C_ERROR;
    }
    errors = I2C_SR1 & SR1_ERRORS;
    if (errors != 0UL) {
        clear_errors(errors);
    }
    /* Normalize the receive control bits only after START/STOP have cleared. */
    I2C_CR1 = (I2C_CR1 | CR1_ACK) & ~CR1_POS;
    return I2C_OK;
}

static uint8_t request_stop(void)
{
    /* SR2.MSL distinguishes our transfer from lost arbitration or a busy bus
     * owned by another controller. Never rewrite CR1 with a request pending. */
    if ((I2C_CR1 & CR1_REQUESTS) != 0UL || (I2C_SR2 & SR2_MSL) == 0UL) {
        return I2C_ERROR;
    }
    I2C_CR1 |= CR1_STOP;
    return I2C_OK;
}

static uint8_t finish_transaction(void)
{
    if (wait_requests_clear() != I2C_OK) {
        return I2C_ERROR;
    }
    I2C_CR1 = (I2C_CR1 | CR1_ACK) & ~CR1_POS;
    return wait_bus_idle();
}

static uint8_t abort_transaction(void)
{
    uint32_t errors = I2C_SR1 & SR1_ERRORS;
    if (errors != 0UL) {
        clear_errors(errors);
    }
    if (wait_requests_clear() != I2C_OK) {
        return I2C_ERROR;
    }
    if ((I2C_SR2 & SR2_MSL) != 0UL && request_stop() != I2C_OK) {
        return I2C_ERROR;
    }
    (void)finish_transaction();
    return I2C_ERROR;
}

/* The EV6/EV7 tail operations must not be delayed by an interrupt. Restore
 * the caller's original IRQ mask, including an already masked PRIMASK. */
static uint32_t irq_save(void)
{
    uint32_t primask;
    __asm__ volatile ("mrs %0, primask\n\tcpsid i" : "=r" (primask) :: "memory");
    return primask;
}

static void irq_restore(uint32_t primask)
{
    __asm__ volatile ("msr primask, %0" :: "r" (primask) : "memory");
}

static void clear_addr_flag(void)
{
    (void)I2C_SR1;
    (void)I2C_SR2;
}

void i2c_init(void)
{
    if (wait_requests_clear() != I2C_OK || (I2C_SR2 & SR2_MSL) != 0UL) {
        return;
    }
    I2C_CR1 &= ~CR1_PE;
    I2C_CR2 = (I2C_CR2 & ~0x3FUL) | PCLK1_MHZ;
    I2C_OAR1 = (1UL << 14); /* Required even in 7-bit controller mode. */
    I2C_CCR = STANDARD_CCR; /* 42 MHz / (2 * 100 kHz). */
    I2C_TRISE = STANDARD_TRISE; /* 1000 ns / (1 / 42 MHz) + 1. */
    I2C_CR1 |= CR1_PE | CR1_ACK;
}

uint8_t i2c_write(uint8_t slave_addr, uint8_t *data, uint8_t len)
{
    uint16_t i;

    if ((len != 0U && data == 0) || begin_transaction() != I2C_OK) {
        return I2C_ERROR;
    }
    I2C_CR1 |= CR1_START;
    if (wait_sr1(SR1_SB) != I2C_OK) {
        return abort_transaction();
    }
    I2C_DR = (uint32_t)slave_addr << 1;
    if (wait_sr1(SR1_ADDR) != I2C_OK) {
        return abort_transaction();
    }
    clear_addr_flag();

    for (i = 0U; i < len; ++i) {
        if (wait_sr1(SR1_TXE) != I2C_OK) {
            return abort_transaction();
        }
        I2C_DR = data[i];
    }
    /* An address-only write is a valid probe; TXE is its EV8_2 event. */
    if (wait_sr1(len == 0U ? SR1_TXE : SR1_BTF) != I2C_OK ||
        request_stop() != I2C_OK) {
        return abort_transaction();
    }
    return finish_transaction();
}

uint8_t i2c_read(uint8_t slave_addr, uint8_t *buf, uint8_t len)
{
    uint16_t i = 0U;
    uint16_t remaining = len;
    uint32_t primask;

    if (len == 0U) {
        return I2C_OK;
    }
    if (buf == 0 || begin_transaction() != I2C_OK) {
        return I2C_ERROR;
    }
    I2C_CR1 |= CR1_START;
    if (wait_sr1(SR1_SB) != I2C_OK) {
        return abort_transaction();
    }
    I2C_DR = ((uint32_t)slave_addr << 1) | 1UL;
    if (wait_sr1(SR1_ADDR) != I2C_OK) {
        return abort_transaction();
    }

    if (remaining == 1U) {
        /* EV6: disable ACK before clearing ADDR, then request STOP before
         * the first byte can finish. ADDR holds SCL low until cleared. */
        primask = irq_save();
        I2C_CR1 &= ~CR1_ACK;
        clear_addr_flag();
        if (request_stop() != I2C_OK) {
            irq_restore(primask);
            return abort_transaction();
        }
        irq_restore(primask);
        if (wait_sr1(SR1_RXNE) != I2C_OK) {
            return abort_transaction();
        }
        buf[0] = (uint8_t)I2C_DR;
        return finish_transaction();
    }

    if (remaining == 2U) {
        /* RM0090 two-byte receive: POS delays the NACK to byte two. */
        primask = irq_save();
        I2C_CR1 = (I2C_CR1 & ~CR1_ACK) | CR1_POS;
        clear_addr_flag();
        irq_restore(primask);
        if (wait_sr1(SR1_BTF) != I2C_OK) {
            return abort_transaction();
        }
        primask = irq_save();
        if (request_stop() != I2C_OK) {
            irq_restore(primask);
            return abort_transaction();
        }
        buf[0] = (uint8_t)I2C_DR;
        buf[1] = (uint8_t)I2C_DR;
        irq_restore(primask);
        return finish_transaction();
    }

    clear_addr_flag();
    while (remaining > 3U) {
        if (wait_sr1(SR1_RXNE) != I2C_OK) {
            return abort_transaction();
        }
        buf[i++] = (uint8_t)I2C_DR;
        --remaining;
    }
    /* BTF holds SCL low with N-2 in DR and N-1 in the shift register. */
    if (wait_sr1(SR1_BTF) != I2C_OK) {
        return abort_transaction();
    }
    primask = irq_save();
    I2C_CR1 &= ~CR1_ACK;
    buf[i++] = (uint8_t)I2C_DR;
    irq_restore(primask);
    /* After N arrives, BTF holds SCL again until STOP and both reads. */
    if (wait_sr1(SR1_BTF) != I2C_OK) {
        return abort_transaction();
    }
    primask = irq_save();
    if (request_stop() != I2C_OK) {
        irq_restore(primask);
        return abort_transaction();
    }
    buf[i++] = (uint8_t)I2C_DR;
    buf[i] = (uint8_t)I2C_DR;
    irq_restore(primask);
    return finish_transaction();
}
