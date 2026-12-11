
// ------------------------------------------------------------------------------------------------------------------------
// UART
// ------------------------------------------------------------------------------------------------------------------------

#ifndef EMU_LINUX
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include "driver/uart.h"
#pragma GCC diagnostic pop
#endif

// ------------------------------------------------------------------------------------------------------------------------

#define UART_PORT_NUM            UART_NUM_1
#define UART_BAUD_DEFAULT        9600
#define UART_RX_BUF_SIZE_MIN     (UART_HW_FIFO_LEN(UART_PORT_NUM) + 1)
#define UART_RX_BUF_SIZE_DEFAULT 512
#define UART_TX_BUF_SIZE_MIN     (UART_HW_FIFO_LEN(UART_PORT_NUM) + 1)
#define UART_TX_BUF_SIZE_DEFAULT 256

/* STATE PER PORT, and a port argument on every call.
 *
 * One controller re-pointed between devices is enough while they take turns -- a sense-and-send
 * cycle reads its sensors and only then powers the radio. It stops being enough the moment two
 * devices must be listening at the same time: a node that receives continuously cannot hand its
 * uart to a GNSS for thirty seconds and call what comes back a measurement of anything.
 *
 * So the port is a parameter, and each driver names the one it was given. Nothing here assumes a
 * single device any more, and a board that still multiplexes simply passes UART_PORT_NUM twice. */
#define HW_UART_PORTS            UART_NUM_MAX

// ------------------------------------------------------------------------------------------------------------------------

static gpio_num_t s_uart_tx[HW_UART_PORTS], s_uart_rx[HW_UART_PORTS];
static bool s_uart_installed[HW_UART_PORTS] = { false };

// ------------------------------------------------------------------------------------------------------------------------

static inline void _hw_uart_pins_enable(void) {
    // tx/rx enabled by uart_set_pin()
}

// ------------------------------------------------------------------------------------------------------------------------

static inline void _hw_uart_pins_disable(const uart_port_t port) {
    // tx/rx released by uart_driver_delete() anyway
    const gpio_num_t tx = s_uart_tx[port], rx = s_uart_rx[port];
    if (tx != GPIO_NUM_NC && rx != GPIO_NUM_NC)
        hw_gpio_cfg_disable_two(tx, rx);
    else if (tx != GPIO_NUM_NC)
        hw_gpio_cfg_disable(tx);
    else if (rx != GPIO_NUM_NC)
        hw_gpio_cfg_disable(rx);
}

// ------------------------------------------------------------------------------------------------------------------------

esp_err_t hw_uart_start(const uart_port_t port, const gpio_num_t tx, const gpio_num_t rx, const int baud, const int rx_buf_size, const int tx_buf_size) {
    assert(port >= 0 && port < HW_UART_PORTS);
    assert(!s_uart_installed[port]);

    s_uart_tx[port] = tx;
    s_uart_rx[port] = rx;

    esp_err_t ret = ESP_OK;

    _hw_uart_pins_enable();

    /* ESP_INTR_FLAG_IRAM is the OTHER HALF of CONFIG_UART_ISR_IN_IRAM, and neither works alone. It
       asks for an interrupt that keeps running while the cache is disabled -- which is what a flash
       write does. Without it a write to flash blinds this UART until it finishes, the 128-byte FIFO
       overflows, and a frame vanishes with nothing logged: measured as 50% frame loss on a relay
       whose recorder was writing every frame it heard. */
    ESP_ERROR_CHECK(uart_driver_install(port, rx_buf_size, tx_buf_size, 0, NULL, ESP_INTR_FLAG_IRAM));
    s_uart_installed[port] = true;

    /*
     * WHEN THE DRIVER HANDS US WHAT THE FIFO ALREADY HAS -- and the defaults get this wrong for a
     * device that is paced by something slower than the wire (EXPERIMENT 2026-12-10).
     *
     * ESP-IDF moves bytes out of the hardware FIFO into the ring buffer that uart_read_bytes()
     * reads from on exactly two triggers: the FIFO reaching a FILL THRESHOLD
     * (UART_FULL_THRESH_DEFAULT = 120 of the 128 bytes the FIFO holds), or the line going IDLE for
     * an RX TIMEOUT (UART_TOUT_THRESH_DEFAULT = 10 symbol times). Until one of them fires, the
     * bytes exist, sit in the FIFO, and are INVISIBLE to a reader.
     *
     * THE E22 TRIPS BOTH. It streams a received packet to us paced by the AIR rate, not the uart
     * rate: at 2400bps air that is one byte every ~3.3ms, while a byte at 9600 baud takes ~1.04ms.
     * So the line is idle ~2.2 symbol times between bytes -- under 10, so the timeout NEVER fires
     * mid-packet -- and the FIFO therefore has to reach 120 before a reader sees anything at all.
     * The reader then drains those 120 and waits for byte 121, which needs ANOTHER 120-byte fill:
     * ~400ms away. Every frame-delimiting-by-silence read in this codebase calls that the end of a
     * frame, and the remainder is read as a fresh one -- a tail that decodes to a station nobody
     * owns. Exactly 119 payload bytes plus one RSSI byte. Constant, which is what gave it away:
     * a timing fault moves, a threshold does not.
     *
     * SO BOTH COME DOWN. The threshold so a trickle becomes visible promptly, and the timeout so
     * the gaps BETWEEN bytes are enough to flush rather than needing ten byte-times of silence.
     * Neither costs throughput -- they cost interrupts, and only while bytes are actually arriving.
     */
    (void)uart_set_rx_full_threshold(port, 4);
    (void)uart_set_rx_timeout(port, 1);

    ESP_GOTO_ON_ERROR(uart_param_config(port,
                                        &(const uart_config_t){
                                            .baud_rate = baud,
                                            .data_bits = UART_DATA_8_BITS,
                                            .parity = UART_PARITY_DISABLE,
                                            .stop_bits = UART_STOP_BITS_1,
                                            .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
#ifdef CONFIG_PM_ENABLE
                                            // Under power management the APB clock scales with the CPU (DFS), which corrupts the baud
                                            // divider and the peer reads back 0 bytes. XTAL is a fixed clock independent of DFS, so the
                                            // UART stays reliable. Only PM builds (e.g. the always-on relay) take this path; every other
                                            // consumer keeps UART_SCLK_DEFAULT byte-for-byte.
                                            .source_clk = UART_SCLK_XTAL,
#else
                                            .source_clk = UART_SCLK_DEFAULT,
#endif
                                        }),
                      hw_uart_start_failed, __func__, "uart_param_config");
    ESP_GOTO_ON_ERROR(uart_set_pin(port, tx, rx, GPIO_NUM_NC, GPIO_NUM_NC), hw_uart_start_failed, __func__, "uart_set_pin");
    ESP_GOTO_ON_ERROR(uart_flush_input(port), hw_uart_start_failed, __func__, "uart_flush_input");

    ESP_LOGD("hw_uart", "started: port=%d, tx=%d, rx=%d, baud=%d, rx_buf=%d, tx_buf=%d", (int)port, tx, rx, baud, rx_buf_size, tx_buf_size);

    return ESP_OK;

hw_uart_start_failed:
    ESP_ERROR_CHECK(uart_driver_delete(port));
    s_uart_installed[port] = false;
    _hw_uart_pins_disable(port);
    return ret;
}

// ------------------------------------------------------------------------------------------------------------------------

void hw_uart_stop(const uart_port_t port) {
    assert(port >= 0 && port < HW_UART_PORTS);
    assert(s_uart_installed[port]);

    ESP_ERROR_CHECK(uart_driver_delete(port));
    s_uart_installed[port] = false;
    _hw_uart_pins_disable(port);

    ESP_LOGD("hw_uart", "stopped: port=%d, pins released", (int)port);
}

// ------------------------------------------------------------------------------------------------------------------------

static inline int hw_uart_write(const uart_port_t port, const uint8_t *const data, const size_t len) {
    return uart_write_bytes(port, data, len);
}

// ------------------------------------------------------------------------------------------------------------------------

static inline esp_err_t hw_uart_wait_tx_done(const uart_port_t port, const int timeout_ms) {
    return uart_wait_tx_done(port, pdMS_TO_TICKS(timeout_ms));
}

// ------------------------------------------------------------------------------------------------------------------------

static inline int hw_uart_read(const uart_port_t port, uint8_t *const buf, const size_t len, const int timeout_ms) {
    return uart_read_bytes(port, buf, len, pdMS_TO_TICKS(timeout_ms));
}

// ------------------------------------------------------------------------------------------------------------------------

static inline size_t hw_uart_available(const uart_port_t port) {
    size_t n = 0;
    return (uart_get_buffered_data_len(port, &n) == ESP_OK) ? n : 0;
}

// ------------------------------------------------------------------------------------------------------------------------

static inline esp_err_t hw_uart_flush(const uart_port_t port) {
    return uart_flush_input(port);
}

// ------------------------------------------------------------------------------------------------------------------------
