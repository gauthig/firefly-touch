#include "valve_control_driver.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "valve_control";

/* TCA9554 register-pointer model (unlike CH422G's fixed-address-per-
 * register scheme): one device address, four registers selected by a
 * pointer byte sent before each access. */
#define TCA9554_I2C_ADDR       0x20u
#define TCA9554_REG_INPUT      0x00u
#define TCA9554_REG_OUTPUT     0x01u
#define TCA9554_REG_POLARITY   0x02u
#define TCA9554_REG_CONFIG     0x03u  /* bit=1 -> input (chip default: all input) */

/* DI GPIOs per DRAINMASTER-VALVES.md §7 "Board access": DI1 = GPIO4
 * (grey), DI2 = GPIO5 (black). DI3-DI8 are unused by this design. */
#define VALVE_DI_GPIO_GREY   GPIO_NUM_4
#define VALVE_DI_GPIO_BLACK  GPIO_NUM_5

static i2c_master_dev_handle_t s_tca9554;
static esp_timer_handle_t s_watchdog;

static esp_err_t tca9554_write_reg(uint8_t reg, uint8_t value)
{
    const uint8_t buf[2] = { reg, value };
    return i2c_master_transmit(s_tca9554, buf, sizeof(buf), 100);
}

static esp_err_t tca9554_read_reg(uint8_t reg, uint8_t *value_out)
{
    return i2c_master_transmit_receive(s_tca9554, &reg, 1, value_out, 1, 100);
}

/* Writes "everything off" and reads the chip's output register back. */
static esp_err_t write_off_verified(void)
{
    esp_err_t err = tca9554_write_reg(TCA9554_REG_OUTPUT, VALVE_MASK_ALL_OFF);
    uint8_t readback = 0xFFu;
    if (err == ESP_OK) {
        err = tca9554_read_reg(TCA9554_REG_OUTPUT, &readback);
    }
    if (err == ESP_OK && readback != VALVE_MASK_ALL_OFF) {
        err = ESP_ERR_INVALID_RESPONSE;
    }
    return err;
}

/*
 * Independent of whatever the driving task believes it's doing --
 * DRAINMASTER-VALVES.md §7 Rule 3. Re-arms itself until the chip confirms the
 * relays are off: a single failed write must not leave a motor powered.
 */
static void watchdog_cb(void *arg)
{
    (void)arg;
    static uint32_t s_failures;
    const esp_err_t err = write_off_verified();
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "watchdog: relays released (after %u failed tries)", (unsigned)s_failures);
        s_failures = 0;
        return;
    }
    if (s_failures++ % 50u == 0u) {
        ESP_LOGE(TAG, "watchdog: relay release failed: %s -- retrying", esp_err_to_name(err));
    }
    esp_timer_start_once(s_watchdog, (uint64_t)VALVE_RELEASE_RETRY_MS * 1000u);
}

/* All relays off. If the chip does not confirm it, the timer keeps trying. */
static esp_err_t force_off(void)
{
    const esp_err_t err = write_off_verified();
    esp_timer_stop(s_watchdog);   /* idempotent if already stopped */
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "relay release failed: %s -- retrying", esp_err_to_name(err));
        esp_timer_start_once(s_watchdog, (uint64_t)VALVE_RELEASE_RETRY_MS * 1000u);
    }
    return err;
}

esp_err_t valve_control_driver_init(i2c_master_bus_handle_t bus)
{
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TCA9554_I2C_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &cfg, &s_tca9554),
                         TAG, "add TCA9554 device");

    /* Probe: a config-register read fails cleanly (I2C NACK) if nothing is
     * at 0x20, which is exactly bring-up step 1's question. */
    uint8_t probe;
    esp_err_t err = tca9554_read_reg(TCA9554_REG_CONFIG, &probe);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 not responding at 0x%02x: %s",
                 TCA9554_I2C_ADDR, esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "TCA9554 present at 0x%02x", TCA9554_I2C_ADDR);

    /* All eight relay-driver pins to output, all off, before anything else
     * touches them. */
    ESP_RETURN_ON_ERROR(tca9554_write_reg(TCA9554_REG_OUTPUT, VALVE_MASK_ALL_OFF),
                         TAG, "clear outputs");
    ESP_RETURN_ON_ERROR(tca9554_write_reg(TCA9554_REG_CONFIG, 0x00u),
                         TAG, "configure all-output");

    const gpio_config_t di_cfg = {
        .pin_bit_mask = (1ULL << VALVE_DI_GPIO_GREY) | (1ULL << VALVE_DI_GPIO_BLACK),
        .mode = GPIO_MODE_INPUT,
        /* Idle (opto off) must read HIGH. Bench 2026-10-16: DI1 (GPIO4) read
         * LOW with its terminal empty and its board LED off, while DI3..DI8
         * idled high -- a pin with no working external pull-up floats. The
         * internal pull-up is harmless where the board already has one. */
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&di_cfg), TAG, "configure DI GPIOs");

    const esp_timer_create_args_t timer_args = {
        .callback = watchdog_cb,
        .name = "valve_watchdog",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &s_watchdog), TAG, "create watchdog timer");

    ESP_LOGI(TAG, "driver initialized");
    return ESP_OK;
}

esp_err_t valve_control_apply(uint8_t mask)
{
    if (!valve_mask_is_safe(mask)) {
        ESP_LOGE(TAG, "interlock: refused mask 0x%02x", mask);
        force_off();
        return ESP_ERR_INVALID_ARG;
    }
    if (mask == VALVE_MASK_ALL_OFF) {
        return force_off();
    }

    /* The cut-off is armed BEFORE the relays are energized: the chip can take
     * a write and still report an error, and the motor must never run without
     * the timer (#131). */
    esp_timer_stop(s_watchdog);
    esp_err_t err = esp_timer_start_once(s_watchdog, (uint64_t)VALVE_DRIVE_CEILING_MS * 1000u);
    if (err != ESP_OK) {
        force_off();
        return err;
    }
    err = tca9554_write_reg(TCA9554_REG_OUTPUT, mask);
    if (err == ESP_OK) {
        /* After the output, never before: a chip that reset by itself has every
         * pin an input and its output register at 0xFF. */
        err = tca9554_write_reg(TCA9554_REG_CONFIG, 0x00u);
    }
    if (err != ESP_OK) {
        force_off();
    }
    return err;
}

esp_err_t valve_control_release_all(void)
{
    return valve_control_apply(VALVE_MASK_ALL_OFF);
}

esp_err_t valve_control_read_relays(uint8_t *mask_out)
{
    return tca9554_read_reg(TCA9554_REG_INPUT, mask_out);
}

bool valve_control_read_di_raw(valve_id_t valve)
{
    const gpio_num_t pin = (valve == VALVE_GREY) ? VALVE_DI_GPIO_GREY : VALVE_DI_GPIO_BLACK;
    return gpio_get_level(pin) != 0;
}

bool valve_control_read_di(valve_id_t valve)
{
    const bool raw = valve_control_read_di_raw(valve);
#if CONFIG_FIREFLY_VALVE_DI_ACTIVE_LOW
    return !raw;
#else
    return raw;
#endif
}
