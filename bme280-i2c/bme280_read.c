#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BME280_DEFAULT_BUS  "/dev/i2c-1"
#define BME280_DEFAULT_ADDR 0x76

#define REG_CHIP_ID    0xD0
#define REG_CTRL_HUM   0xF2
#define REG_STATUS     0xF3
#define REG_CTRL_MEAS  0xF4
#define REG_CONFIG     0xF5
#define REG_PRESS_MSB  0xF7

typedef struct
{
    uint16_t dig_T1;
    int16_t  dig_T2;
    int16_t  dig_T3;

    uint16_t dig_P1;
    int16_t  dig_P2;
    int16_t  dig_P3;
    int16_t  dig_P4;
    int16_t  dig_P5;
    int16_t  dig_P6;
    int16_t  dig_P7;
    int16_t  dig_P8;
    int16_t  dig_P9;

    uint8_t  dig_H1;
    int16_t  dig_H2;
    uint8_t  dig_H3;
    int16_t  dig_H4;
    int16_t  dig_H5;
    int8_t   dig_H6;

    int32_t  t_fine;
} bme280_calib_t;

static int i2c_write_reg(int fd, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    ssize_t written = write(fd, buf, sizeof(buf));
    if (written != (ssize_t)sizeof(buf))
    {
        perror("write I2C register");
        return -1;
    }
    return 0;
}

static int i2c_read_regs(int fd, uint8_t reg, uint8_t *buf, size_t len)
{
    if (write(fd, &reg, 1) != 1)
    {
        perror("write I2C register address");
        return -1;
    }
    size_t total = 0;
    while (total < len)
    {
        ssize_t r = read(fd, buf + total, len - total);
        if (r < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            perror("read I2C registers");
            return -1;
        }
        if (r == 0)
        {
            fprintf(stderr, "Unexpected EOF on I2C read\n");
            return -1;
        }
        total += (size_t)r;
    }
    return 0;
}

static int bme280_read_calibration(int fd, bme280_calib_t *cal)
{
    uint8_t p1[26];
    uint8_t p2[7];

    if (i2c_read_regs(fd, 0x88, p1, sizeof(p1)) < 0)
    {
        return -1;
    }
    if (i2c_read_regs(fd, 0xE1, p2, sizeof(p2)) < 0)
    {
        return -1;
    }

    cal->dig_T1 = (uint16_t)((p1[1] << 8) | p1[0]);
    cal->dig_T2 = (int16_t)((p1[3] << 8) | p1[2]);
    cal->dig_T3 = (int16_t)((p1[5] << 8) | p1[4]);

    cal->dig_P1 = (uint16_t)((p1[7] << 8) | p1[6]);
    cal->dig_P2 = (int16_t)((p1[9] << 8) | p1[8]);
    cal->dig_P3 = (int16_t)((p1[11] << 8) | p1[10]);
    cal->dig_P4 = (int16_t)((p1[13] << 8) | p1[12]);
    cal->dig_P5 = (int16_t)((p1[15] << 8) | p1[14]);
    cal->dig_P6 = (int16_t)((p1[17] << 8) | p1[16]);
    cal->dig_P7 = (int16_t)((p1[19] << 8) | p1[18]);
    cal->dig_P8 = (int16_t)((p1[21] << 8) | p1[20]);
    cal->dig_P9 = (int16_t)((p1[23] << 8) | p1[22]);

    cal->dig_H1 = p1[25];
    cal->dig_H2 = (int16_t)((p2[1] << 8) | p2[0]);
    cal->dig_H3 = p2[2];
    cal->dig_H4 = (int16_t)((p2[3] << 4) | (p2[4] & 0x0F));
    cal->dig_H5 = (int16_t)((p2[5] << 4) | ((p2[4] >> 4) & 0x0F));
    cal->dig_H6 = (int8_t)p2[6];

    return 0;
}

static double compensate_temp_c(bme280_calib_t *cal, int32_t adc_T)
{
    int32_t var1 = ((((adc_T >> 3) - ((int32_t)cal->dig_T1 << 1))) * ((int32_t)cal->dig_T2)) >> 11;
    int32_t var2 = (((((adc_T >> 4) - ((int32_t)cal->dig_T1)) *
                      ((adc_T >> 4) - ((int32_t)cal->dig_T1))) >> 12) *
                    ((int32_t)cal->dig_T3)) >> 14;
    cal->t_fine = var1 + var2;
    int32_t T = (cal->t_fine * 5 + 128) >> 8;
    return (double)T / 100.0;
}

static double compensate_press_hpa(const bme280_calib_t *cal, int32_t adc_P)
{
    int64_t var1 = ((int64_t)cal->t_fine) - 128000;
    int64_t var2 = var1 * var1 * (int64_t)cal->dig_P6;
    var2 = var2 + ((var1 * (int64_t)cal->dig_P5) << 17);
    var2 = var2 + (((int64_t)cal->dig_P4) << 35);
    var1 = ((var1 * var1 * (int64_t)cal->dig_P3) >> 8) + ((var1 * (int64_t)cal->dig_P2) << 12);
    var1 = (((((int64_t)1) << 47) + var1)) * ((int64_t)cal->dig_P1) >> 33;

    if (var1 == 0)
    {
        return 0.0;
    }

    int64_t p = 1048576 - adc_P;
    p = (((p << 31) - var2) * 3125) / var1;
    var1 = (((int64_t)cal->dig_P9) * (p >> 13) * (p >> 13)) >> 25;
    var2 = (((int64_t)cal->dig_P8) * p) >> 19;
    p = ((p + var1 + var2) >> 8) + (((int64_t)cal->dig_P7) << 4);

    return ((double)p / 256.0) / 100.0;
}

static double compensate_humidity_pct(const bme280_calib_t *cal, int32_t adc_H)
{
    int32_t v_x1_u32r = cal->t_fine - ((int32_t)76800);
    v_x1_u32r = (((((adc_H << 14) - (((int32_t)cal->dig_H4) << 20) -
                     (((int32_t)cal->dig_H5) * v_x1_u32r)) + ((int32_t)16384)) >> 15) *
                 (((((((v_x1_u32r * ((int32_t)cal->dig_H6)) >> 10) *
                      (((v_x1_u32r * ((int32_t)cal->dig_H3)) >> 11) + ((int32_t)32768))) >> 10) +
                    ((int32_t)2097152)) * ((int32_t)cal->dig_H2) + 8192) >> 14));

    v_x1_u32r = v_x1_u32r - (((((v_x1_u32r >> 15) * (v_x1_u32r >> 15)) >> 7) *
                              ((int32_t)cal->dig_H1)) >> 4);

    if (v_x1_u32r < 0)
    {
        v_x1_u32r = 0;
    }
    if (v_x1_u32r > 419430400)
    {
        v_x1_u32r = 419430400;
    }

    uint32_t h = (uint32_t)(v_x1_u32r >> 12);
    return (double)h / 1024.0;
}

int main(int argc, char *argv[])
{
    const char *bus = BME280_DEFAULT_BUS;
    int addr = BME280_DEFAULT_ADDR;

    if (argc >= 2)
    {
        addr = (int)strtol(argv[1], NULL, 0);
    }
    if (argc >= 3)
    {
        bus = argv[2];
    }

    int fd = open(bus, O_RDWR);
    if (fd < 0)
    {
        perror("open I2C bus");
        return 1;
    }

    if (ioctl(fd, I2C_SLAVE, addr) < 0)
    {
        perror("ioctl I2C_SLAVE");
        close(fd);
        return 1;
    }

    uint8_t chip_id = 0;
    if (i2c_read_regs(fd, REG_CHIP_ID, &chip_id, 1) < 0)
    {
        close(fd);
        return 1;
    }
    if (chip_id != 0x60)
    {
        fprintf(stderr, "Unexpected chip_id=0x%02X (expected 0x60 for BME280)\n", chip_id);
        close(fd);
        return 1;
    }

    bme280_calib_t cal;
    memset(&cal, 0, sizeof(cal));
    if (bme280_read_calibration(fd, &cal) < 0)
    {
        close(fd);
        return 1;
    }

    if (i2c_write_reg(fd, REG_CTRL_HUM, 0x01) < 0)
    {
        close(fd);
        return 1;
    }
    if (i2c_write_reg(fd, REG_CONFIG, 0x00) < 0)
    {
        close(fd);
        return 1;
    }
    if (i2c_write_reg(fd, REG_CTRL_MEAS, 0x25) < 0)
    {
        close(fd);
        return 1;
    }

    uint8_t status = 0;
    for (int i = 0; i < 50; i++)
    {
        usleep(10000);
        if (i2c_read_regs(fd, REG_STATUS, &status, 1) == 0 && (status & 0x08) == 0)
        {
            break;
        }
    }

    uint8_t raw[8];
    if (i2c_read_regs(fd, REG_PRESS_MSB, raw, sizeof(raw)) < 0)
    {
        close(fd);
        return 1;
    }

    int32_t adc_P = (int32_t)((((uint32_t)raw[0] << 12) | ((uint32_t)raw[1] << 4) | ((uint32_t)raw[2] >> 4)));
    int32_t adc_T = (int32_t)((((uint32_t)raw[3] << 12) | ((uint32_t)raw[4] << 4) | ((uint32_t)raw[5] >> 4)));
    int32_t adc_H = (int32_t)((((uint32_t)raw[6] << 8) | (uint32_t)raw[7]));

    double temp_c = compensate_temp_c(&cal, adc_T);
    double press_hpa = compensate_press_hpa(&cal, adc_P);
    double hum_pct = compensate_humidity_pct(&cal, adc_H);

    printf("addr=0x%02X chip_id=0x%02X | Temp: %.2f C | Humidity: %.2f %%RH | Pressure: %.2f hPa\n",
           (unsigned int)addr, (unsigned int)chip_id, temp_c, hum_pct, press_hpa);

    close(fd);
    return 0;
}
