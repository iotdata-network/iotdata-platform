
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// d_platform_linux.h - enough of ESP-IDF, on Linux, to run the d_interface_* drivers against real
// hardware attached to a host.
//
// WHY. The device drivers in this directory are written against ESP-IDF: esp_err_t, ESP_LOG*, the
// ESP_RETURN_ON_* macros, and the hw_uart_* / hw_gpio_* abstraction.
//
// RELATIONSHIP TO THE EMULATOR. app_emu_espidf_esp32c3.c also implements this
// surface under the same EMU_LINUX define, but backs the peripherals with SIMULATORS -- it exists
// to host-test a whole device app. This header instead backs the UART with a real serial port.
// They are alternatives; include exactly one.
//
// USAGE. Define EMU_LINUX (which makes the d_* headers skip their ESP-IDF includes), then:
//
//     #define EMU_LINUX
//     #include "d_platform_linux.h"       // must be FIRST: d_common.h uses what it defines
//     #include "d_common.h"
//     #include "d_interface_e22900t22.h"
//
// Do NOT include d_hardware_uart.h or d_hardware_gpio.h on Linux -- their bodies are written in
// terms of the IDF's uart_*/gpio_* calls. This header provides hw_uart_* / hw_gpio_* directly,
// which is the layer the drivers actually use.
//
// SCOPE. Deliberately only what the E22 driver needs. It is not an ESP-IDF port and should not
// grow into one: if a driver needs more, the honest question is usually whether that driver
// belongs on a host at all.
//
// GPIO IS NOT IMPLEMENTED. hw_gpio_* are accepted and ignored, and a read returns "ready". That is
// sufficient for, and only for, the E22-900T22U (USB) module, which exposes no M0/M1/AUX and
// switches mode over the serial link -- see lora_module_t. A DIP module on a host would need real
// GPIO (libgpiod) and is not supported here.
//
// ------------------------------------------------------------------------------------------------------------------------

#ifndef D_PLATFORM_LINUX_H
#define D_PLATFORM_LINUX_H

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#ifndef PLATFORM_LINUX
#define PLATFORM_LINUX

/* The two it depends on, included rather than assumed: d_platform.h for the vocabulary it
   answers in, d_format.h for snprintf_inline, which the identity scan composes paths with.
   Both are self-contained and guarded, so an application including them again costs nothing. */
#include "d_format.h"
#include "d_platform.h"

// ------------------------------------------------------------------------------------------------------------------------

/* The same two facts for a host: the store is a file, and the ring in front of it can afford to be
   larger because it is ordinary RAM -- and, having no RTC domain, it holds nothing across a
   restart anyway, so its only job is the window between flushes. */
#define D_PERSIST_STORE_FILE      1
#define D_PERSIST_POOL_SZ_DEFAULT 4096u
#endif

// ------------------------------------------------------------------------------------------------------------------------
// errors
// ------------------------------------------------------------------------------------------------------------------------

typedef int esp_err_t;

#define ESP_OK                0
#define ESP_FAIL              (-1)
#define ESP_ERR_NO_MEM        0x101
#define ESP_ERR_INVALID_ARG   0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE  0x104
#define ESP_ERR_NOT_FOUND     0x105
#define ESP_ERR_TIMEOUT       0x107

static inline const char *esp_err_to_name(const esp_err_t e) {
    switch (e) {
    case ESP_OK:
        return "ESP_OK";
    case ESP_FAIL:
        return "ESP_FAIL";
    case ESP_ERR_INVALID_ARG:
        return "ESP_ERR_INVALID_ARG";
    case ESP_ERR_INVALID_STATE:
        return "ESP_ERR_INVALID_STATE";
    case ESP_ERR_INVALID_SIZE:
        return "ESP_ERR_INVALID_SIZE";
    case ESP_ERR_TIMEOUT:
        return "ESP_ERR_TIMEOUT";
    default:
        break;
    }
    /* DEV_ERR_* from d_common.h land here; the number is more use than a wrong name. */
    static char buf[24];
    snprintf(buf, sizeof(buf), "err:0x%X", (unsigned)e);
    return buf;
}

// ------------------------------------------------------------------------------------------------------------------------
// logging
// ------------------------------------------------------------------------------------------------------------------------
//
// Routed through the host app's PRINTF_* if it has them (the gateway does, with timestamps and
// level tags), so driver output is not a second log format in the same file. Otherwise stderr.

/* THE CEILING, and a host has to keep its own: there is no logging framework here to ask. The
   default macros below consult it, so `logl` on a console moves them for real -- and an
   application that defines its own PRINTF_* (the gateway does) honours it by consulting this too,
   rather than by being told about a console it does not know exists. */
static platform_log_level_t _platform_log_level = PLATFORM_LOG_INFO;

static inline platform_log_level_t platform_log_level_get(void) {
    return _platform_log_level;
}

static inline void platform_log_level_set(const platform_log_level_t level) {
    _platform_log_level = level;
}

#define PLATFORM_LOG_WANTED(lvl) (_platform_log_level >= (lvl))

#ifndef PRINTF_INFO
#define PRINTF_INFO(...) \
    do { \
        if (PLATFORM_LOG_WANTED(PLATFORM_LOG_INFO)) \
            fprintf(stderr, __VA_ARGS__); \
    } while (0)
#endif
#ifndef PRINTF_WARN
#define PRINTF_WARN(...) \
    do { \
        if (PLATFORM_LOG_WANTED(PLATFORM_LOG_WARN)) \
            fprintf(stderr, __VA_ARGS__); \
    } while (0)
#endif
#ifndef PRINTF_ERROR
#define PRINTF_ERROR(...) \
    do { \
        if (PLATFORM_LOG_WANTED(PLATFORM_LOG_ERROR)) \
            fprintf(stderr, __VA_ARGS__); \
    } while (0)
#endif
/* DEBUG IS COMPILED, NOT COMPILED OUT, so that raising the ceiling at run time can actually produce
   something. It used to be an empty statement, which made `logl debug` a lie on a host. */
#ifndef PRINTF_DEBUG
#define PRINTF_DEBUG(...) \
    do { \
        if (PLATFORM_LOG_WANTED(PLATFORM_LOG_DEBUG)) \
            fprintf(stderr, __VA_ARGS__); \
    } while (0)
#endif

#define ESP_LOGE(tag, fmt, ...) PRINTF_ERROR("%s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) PRINTF_WARN("%s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) PRINTF_INFO("%s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) PRINTF_DEBUG("%s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) PRINTF_DEBUG("%s: " fmt "\n", tag, ##__VA_ARGS__)

#define ESP_ERROR_CHECK(x) \
    do { \
        const esp_err_t __e = (x); \
        if (__e != ESP_OK) { \
            ESP_LOGE("CHECK", "%s(%d): 0x%X", __FILE__, __LINE__, (unsigned)__e); \
            abort(); \
        } \
    } while (0)

/* The IDF's esp_check.h macros. Same contract: log with context and return/goto on failure. */
#define ESP_RETURN_ON_ERROR(x, tag, fmt, ...) \
    do { \
        const esp_err_t __e = (x); \
        if (__e != ESP_OK) { \
            ESP_LOGE(tag, fmt " [0x%X]", ##__VA_ARGS__, (unsigned)__e); \
            return __e; \
        } \
    } while (0)
#define ESP_RETURN_ON_FALSE(a, err, tag, fmt, ...) \
    do { \
        if (!(a)) { \
            ESP_LOGE(tag, fmt, ##__VA_ARGS__); \
            return (err); \
        } \
    } while (0)
#define ESP_GOTO_ON_ERROR(x, label, tag, fmt, ...) \
    do { \
        const esp_err_t __e = (x); \
        if (__e != ESP_OK) { \
            ESP_LOGE(tag, fmt " [0x%X]", ##__VA_ARGS__, (unsigned)__e); \
            ret = __e; \
            goto label; \
        } \
    } while (0)
#define ESP_GOTO_ON_FALSE(a, err, label, tag, fmt, ...) \
    do { \
        if (!(a)) { \
            ESP_LOGE(tag, fmt, ##__VA_ARGS__); \
            ret = (err); \
            goto label; \
        } \
    } while (0)

// ------------------------------------------------------------------------------------------------------------------------
// system
// ------------------------------------------------------------------------------------------------------------------------

/* Nothing survives a restart on a host the way RTC memory does on the chip, and nothing needs to:
   the gateway is a process, and a restarted process re-reads its config. Plain storage, and the
   magic stamp in _RTC_DATA_INIT then simply always initialises. */
#define RTC_NOINIT_ATTR
#define RTC_DATA_ATTR

// ------------------------------------------------------------------------------------------------------------------------

/* THE WALL CLOCK, and the one place a port has to think about one. hw_time_ms() is what anything
   that must HAPPEN runs on -- it exists from reset and never steps -- so this is for the other two
   jobs only: an instant a reader reads as a date, and a stamp another host compares against its
   own clock. time_t is the platform's own, 2038 and all: when that has to change, it changes here.
   See hw_clock_is_set() in d_common.h -- the value may be nothing but seconds since boot. */
static inline time_t hw_clock(void) {
    return time(NULL);
}

static inline int64_t esp_timer_get_time(void) {
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static inline uint32_t esp_random(void) {
    return (uint32_t)random();
}

/* A stand-in for the CPU cycle counter. __JITTER() samples it around a 1us delay to harvest
   entropy from clock wander; nanosecond wall time serves the same purpose on a host, where there
   is far more jitter available than on a microcontroller. */
static inline uint32_t esp_cpu_get_cycle_count(void) {
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_nsec;
}

static inline void ets_delay_us(const uint32_t us) {
    (void)nanosleep(&(struct timespec){ .tv_sec = 0, .tv_nsec = (long)us * 1000L }, NULL);
}

static inline int esp_task_wdt_reset(void) {
    return ESP_OK;
}

static inline void esp_rom_delay_us(const uint32_t us) {
    (void)nanosleep(&(struct timespec){ .tv_sec = (time_t)(us / 1000000u), .tv_nsec = (long)(us % 1000000u) * 1000L }, NULL);
}

#define pdMS_TO_TICKS(ms) (ms)
static inline void vTaskDelay(const uint32_t ms) {
    (void)nanosleep(&(struct timespec){ .tv_sec = (time_t)(ms / 1000u), .tv_nsec = (long)(ms % 1000u) * 1000000L }, NULL);
}

// ------------------------------------------------------------------------------------------------------------------------
// IDENTITY
// ------------------------------------------------------------------------------------------------------------------------

static inline bool _platform_sysfs(const char *const path, char *const out, const size_t size) {
    bool ok = false;
    FILE *const f = fopen(path, "re");
    if (f != NULL) {
        ok = (fgets(out, (int)size, f) != NULL);
        (void)fclose(f);
        if (ok)
            out[strcspn(out, "\r\n")] = '\0';
    }
    return ok;
}

static inline uint32_t _platform_hash32(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s != '\0'; s++) {
        h ^= (uint32_t)(unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

/*
 * The lowest-named interface that is both ethernet (type 1) and carries a PERMANENT address
 * (addr_assign_type 0). Both filters matter: the permanence test is what keeps a docker bridge, a
 * veth or a bond -- whose addresses are generated, and change with the day's containers -- from
 * becoming the node's identity, and lowest-name makes the choice the same on every boot regardless
 * of the order the kernel happened to probe them in.
 */
static inline bool platform_identity_mac(uint8_t mac[6]) {
    char best[256] = { 0 }, path[320], buf[64];
    DIR *const dir = opendir("/sys/class/net");
    if (dir != NULL) {
        const struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (ent->d_name[0] != '.' && strcmp(ent->d_name, "lo") != 0)
                if (_platform_sysfs(snprintf_inline(path, sizeof(path), "/sys/class/net/%s/type", ent->d_name), buf, sizeof(buf)) || atoi(buf) != 1)                 /* ARPHRD_ETHER */
                    if (_platform_sysfs(snprintf_inline(path, sizeof(path), "/sys/class/net/%s/addr_assign_type", ent->d_name), buf, sizeof(buf)) || atoi(buf) != 0) /* NET_ADDR_PERM */
                        if (best[0] == '\0' || strcmp(ent->d_name, best) < 0)
                            snprintf(best, sizeof(best), "%s", ent->d_name);
        }
        (void)closedir(dir);
    }
    if (best[0] != '\0') {
        unsigned int v[6];
        if (_platform_sysfs(snprintf_inline(path, sizeof(path), "/sys/class/net/%s/address", best), buf, sizeof(buf)) && sscanf(buf, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6) {
            for (int i = 0; i < 6; i++)
                mac[i] = (uint8_t)v[i];
            return true;
        }
    }
    for (int i = 0; i < 6; i++)
        mac[i] = 0;
    return false;
}

/* THE HOSTNAME, hashed: the weakest of the identities and the only one a box with no permanent NIC
   has. It is stable across reboots and changes when somebody renames the host, which is exactly
   what the node layer warns about when it has to fall back to this. */
static inline uint32_t platform_identity_alt32(void) {
    char host[256];
    if (gethostname(host, sizeof(host)) != 0)
        host[0] = '\0';
    host[sizeof(host) - 1] = '\0';
    return _platform_hash32(host);
}

static inline const char *platform_identity_alt_name(char *const buf, const size_t size) {
    if (buf != NULL && size > 0) {
        if (gethostname(buf, size) != 0)
            buf[0] = '\0';
        buf[size - 1] = '\0';
    }
    return buf;
}

// ------------------------------------------------------------------------------------------------------------------------

/* A HOST DOES NOT TELL US WHY IT BOOTED, not portably and not without root -- /proc/uptime and the
   journal are both guesses about a different question. UNKNOWN is the honest answer. */
static inline platform_reset_t platform_reset_reason(void) {
    return PLATFORM_RESET_UNKNOWN;
}

// ------------------------------------------------------------------------------------------------------------------------
// GPIO
// ------------------------------------------------------------------------------------------------------------------------

typedef int gpio_num_t;

#define GPIO_NUM_NC                  (-1)
#define GPIO_IS_VALID_GPIO(n)        ((n) >= 0)
#define GPIO_IS_VALID_OUTPUT_GPIO(n) ((n) >= 0)
#define GPIO_IS_VALID_INPUT_GPIO(n)  ((n) >= 0)

static inline esp_err_t gpio_hold_en(__attribute__((unused)) const gpio_num_t pin) {
    return ESP_OK;
}
static inline esp_err_t gpio_hold_dis(__attribute__((unused)) const gpio_num_t pin) {
    return ESP_OK;
}
static inline void gpio_deep_sleep_hold_en(void) {
}
static inline void gpio_deep_sleep_hold_dis(void) {
}
static inline void hw_gpio_cfg_enable_input(__attribute__((unused)) const gpio_num_t pin, __attribute__((unused)) const bool pullup) {
}
static inline void hw_gpio_cfg_enable_output(__attribute__((unused)) const gpio_num_t pin) {
}
static inline void hw_gpio_cfg_disable(__attribute__((unused)) const gpio_num_t pin) {
}
static inline void hw_gpio_cfg_disable_two(__attribute__((unused)) const gpio_num_t a, __attribute__((unused)) const gpio_num_t b) {
}
static inline void hw_gpio_cfg_disable_four(__attribute__((unused)) const gpio_num_t a, __attribute__((unused)) const gpio_num_t b, __attribute__((unused)) const gpio_num_t c, __attribute__((unused)) const gpio_num_t d) {
}
static inline void hw_gpio_set(__attribute__((unused)) const gpio_num_t pin, __attribute__((unused)) const bool level) {
}
static inline bool hw_gpio_get(__attribute__((unused)) const gpio_num_t pin) {
    return true;
}
static inline void hw_gpio_revoke_two(__attribute__((unused)) const gpio_num_t a, __attribute__((unused)) const gpio_num_t b) {
}

// ------------------------------------------------------------------------------------------------------------------------
// UART -- a real serial port
// ------------------------------------------------------------------------------------------------------------------------
//
// The device path is not a pin number, so set it before the driver's setup call: hw_uart_set_device("/dev/e22900t22u");
//
// ------------------------------------------------------------------------------------------------------------------------

#ifndef HW_UART_DEVICE_DEFAULT
#define HW_UART_DEVICE_DEFAULT "/dev/e22900t22u"
#endif

#define UART_BAUD_DEFAULT        9600
#define UART_RX_BUF_SIZE_MIN     256
#define UART_RX_BUF_SIZE_DEFAULT 512
#define UART_TX_BUF_SIZE_MIN     256
#define UART_TX_BUF_SIZE_DEFAULT 256

static int s_hw_uart_fd = -1;
static const char *s_hw_uart_device = HW_UART_DEVICE_DEFAULT;

static inline void hw_uart_set_device(const char *const path) {
    if (path != NULL && *path != '\0')
        s_hw_uart_device = path;
}

static inline const char *hw_uart_get_device(void) {
    return s_hw_uart_device;
}

static inline speed_t _hw_uart_speed(const int baud) {
    switch (baud) {
    case 9600:
        return B9600;
    case 19200:
        return B19200;
    case 38400:
        return B38400;
    case 57600:
        return B57600;
    case 115200:
        return B115200;
    default:
        return B9600; /* the E22's factory rate, and the only one this driver asks for */
    }
}

/* Linux has ONE serial device, named by hw_uart_set_device(), so the port argument the esp32 side
   uses to tell two controllers apart is nominal here -- accepted and ignored. It exists so a driver
   compiles unchanged against either platform, which is the whole point of this seam. */
#ifndef UART_PORT_NUM
#define UART_PORT_NUM 0
#endif

static inline esp_err_t hw_uart_start(__attribute__((unused)) const int port, __attribute__((unused)) const gpio_num_t tx, __attribute__((unused)) const gpio_num_t rx, const int baud, __attribute__((unused)) const int rx_buf_size,
                                      __attribute__((unused)) const int tx_buf_size) {
    if (s_hw_uart_fd >= 0)
        return ESP_ERR_INVALID_STATE;

    const int fd = open(s_hw_uart_device, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        ESP_LOGE("hw_uart", "open %s: %s", s_hw_uart_device, strerror(errno));
        return ESP_FAIL;
    }

    struct termios tty;
    if (tcgetattr(fd, &tty) != 0) {
        ESP_LOGE("hw_uart", "tcgetattr: %s", strerror(errno));
        close(fd);
        return ESP_FAIL;
    }
    cfmakeraw(&tty); /* 8N1, no echo, no translation -- this is a binary protocol */
    tty.c_cflag &= (tcflag_t) ~(PARENB | CSTOPB | CRTSCTS);
    tty.c_cflag |= (CS8 | CREAD | CLOCAL);
    tty.c_cc[VMIN] = 0; /* reads never block; poll() does the waiting */
    tty.c_cc[VTIME] = 0;
    (void)cfsetispeed(&tty, _hw_uart_speed(baud));
    (void)cfsetospeed(&tty, _hw_uart_speed(baud));
    if (tcsetattr(fd, TCSANOW, &tty) != 0) {
        ESP_LOGE("hw_uart", "tcsetattr: %s", strerror(errno));
        close(fd);
        return ESP_FAIL;
    }
    (void)tcflush(fd, TCIOFLUSH);

    s_hw_uart_fd = fd;
    ESP_LOGD("hw_uart", "started: %s @ %d", s_hw_uart_device, baud);
    return ESP_OK;
}

static inline int hw_uart_write(__attribute__((unused)) const int port, const uint8_t *const data, const size_t len) {
    if (s_hw_uart_fd < 0)
        return -1;
    size_t off = 0;
    while (off < len) { /* short writes are normal on a tty */
        const ssize_t n = write(s_hw_uart_fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN)
                break;
            if (poll(&(struct pollfd){ .fd = s_hw_uart_fd, .events = POLLOUT }, 1, 1000) <= 0)
                break;
        }
        off += (size_t)n;
    }
    return (int)off;
}

static inline esp_err_t hw_uart_wait_tx_done(__attribute__((unused)) const int port, __attribute__((unused)) const int timeout_ms) {
    if (s_hw_uart_fd < 0)
        return ESP_ERR_INVALID_STATE;
    return tcdrain(s_hw_uart_fd) == 0 ? ESP_OK : ESP_FAIL;
}

static inline int hw_uart_read(__attribute__((unused)) const int port, uint8_t *const buf, const size_t len, const int timeout_ms) {
    if (s_hw_uart_fd < 0)
        return -1;
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    size_t got = 0;
    while (got < len) {
        const int64_t remain_us = deadline - esp_timer_get_time();
        if (remain_us <= 0)
            break;
        const int pr = poll(&(struct pollfd){ .fd = s_hw_uart_fd, .events = POLLIN }, 1, (int)(remain_us / 1000) + 1);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr == 0)
            break; /* timed out with fewer than len bytes: normal, and how frames are delimited */
        const ssize_t n = read(s_hw_uart_fd, buf + got, len - got);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            break;
        }
        if (n == 0)
            break;
        got += (size_t)n;
    }
    return (int)got;
}

static inline size_t hw_uart_available(__attribute__((unused)) const int port) {
    int n = 0;
    return (s_hw_uart_fd >= 0 && ioctl(s_hw_uart_fd, FIONREAD, &n) == 0 && n > 0) ? (size_t)n : 0;
}

static inline esp_err_t hw_uart_flush(__attribute__((unused)) const int port) {
    if (s_hw_uart_fd < 0)
        return ESP_ERR_INVALID_STATE;
    return tcflush(s_hw_uart_fd, TCIFLUSH) == 0 ? ESP_OK : ESP_FAIL;
}

static inline void hw_uart_stop(__attribute__((unused)) const int port) {
    if (s_hw_uart_fd >= 0) {
        (void)tcdrain(s_hw_uart_fd);
        close(s_hw_uart_fd);
        s_hw_uart_fd = -1;
        ESP_LOGD("hw_uart", "stopped");
    }
}

// ------------------------------------------------------------------------------------------------------------------------

#endif /* D_PLATFORM_LINUX_H */
