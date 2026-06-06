#include "mfrc522.h"
#include "main.h"
#include "cmsis_os.h"
#include <string.h>

extern SPI_HandleTypeDef hspi1;

/* ---------- MFRC522 register map (subset used here) ---------- */
#define CommandReg        0x01
#define ComIEnReg         0x02
#define ComIrqReg         0x04
#define ErrorReg          0x06
#define FIFODataReg       0x09
#define FIFOLevelReg      0x0A
#define ControlReg        0x0C
#define BitFramingReg     0x0D
#define ModeReg           0x11
#define TxControlReg      0x14
#define TxASKReg          0x15
#define TModeReg          0x2A
#define TPrescalerReg     0x2B
#define TReloadRegH       0x2C
#define TReloadRegL       0x2D

/* ---------- PCD commands ---------- */
#define PCD_IDLE          0x00
#define PCD_TRANSCEIVE    0x0C
#define PCD_RESETPHASE    0x0F

/* ---------- PICC commands (ISO 14443-3 Type A) ---------- */
#define PICC_REQIDL       0x26
#define PICC_ANTICOLL     0x93
#define PICC_HALT         0x50

#define MFRC_OK           0
#define MFRC_NOTAG       -1
#define MFRC_ERR         -2
#define MFRC_BADBCC      -3

static inline void cs_low(void)
{
    HAL_GPIO_WritePin(MFRC_CS_GPIO_Port, MFRC_CS_Pin, GPIO_PIN_RESET);
}
static inline void cs_high(void)
{
    HAL_GPIO_WritePin(MFRC_CS_GPIO_Port, MFRC_CS_Pin, GPIO_PIN_SET);
}

static void write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { (uint8_t)((reg << 1) & 0x7E), val };
    cs_low();
    HAL_SPI_Transmit(&hspi1, buf, 2, 50);
    cs_high();
}

static uint8_t read_reg(uint8_t reg)
{
    uint8_t tx[2] = { (uint8_t)(((reg << 1) & 0x7E) | 0x80), 0x00 };
    uint8_t rx[2] = { 0, 0 };
    cs_low();
    HAL_SPI_TransmitReceive(&hspi1, tx, rx, 2, 50);
    cs_high();
    return rx[1];
}

static void set_bits(uint8_t reg, uint8_t mask)   { write_reg(reg, (uint8_t)(read_reg(reg) |  mask)); }
static void clear_bits(uint8_t reg, uint8_t mask) { write_reg(reg, (uint8_t)(read_reg(reg) & ~mask)); }

static void antenna_on(void)
{
    if ((read_reg(TxControlReg) & 0x03) != 0x03) {
        set_bits(TxControlReg, 0x03);
    }
}

void mfrc522_init(void)
{
    /* Hard reset via NRST pin */
    HAL_GPIO_WritePin(MFRC_RST_GPIO_Port, MFRC_RST_Pin, GPIO_PIN_RESET);
    HAL_Delay(10);
    HAL_GPIO_WritePin(MFRC_RST_GPIO_Port, MFRC_RST_Pin, GPIO_PIN_SET);
    HAL_Delay(50);

    /* Soft reset */
    write_reg(CommandReg, PCD_RESETPHASE);
    HAL_Delay(50);

    /* Internal timer: ~25 ms timeout for transceive operations.
     * f_timer = 13.56 MHz / (2 * (TPrescaler + 1)) → with 0x0D3E ≈ 2 kHz tick. */
    write_reg(TModeReg,      0x8D);   /* TAuto = 1, prescaler high nibble */
    write_reg(TPrescalerReg, 0x3E);
    write_reg(TReloadRegL,   30);
    write_reg(TReloadRegH,   0);

    write_reg(TxASKReg, 0x40);        /* force 100 % ASK */
    write_reg(ModeReg,  0x3D);        /* CRC preset 0x6363 (ISO 14443-3) */

    antenna_on();
}

/* Run a TRANSCEIVE through the FIFO. send → out_buf bits returned.
 * `out_buf_max` is the caller's buffer size — prevents FIFO overruns from
 * smashing the caller's stack when SPI returns garbage. */
static int transceive(const uint8_t *send, uint8_t send_len,
                      uint8_t *out_buf, uint8_t out_buf_max,
                      uint16_t *out_bits)
{
    const uint8_t irq_en   = 0x77;
    const uint8_t irq_wait = 0x30;   /* RxIRq | IdleIRq */

    write_reg(ComIEnReg, (uint8_t)(irq_en | 0x80));
    clear_bits(ComIrqReg, 0x80);
    set_bits(FIFOLevelReg, 0x80);     /* flush FIFO */
    write_reg(CommandReg, PCD_IDLE);

    for (uint8_t i = 0; i < send_len; i++) {
        write_reg(FIFODataReg, send[i]);
    }
    write_reg(CommandReg, PCD_TRANSCEIVE);
    set_bits(BitFramingReg, 0x80);    /* StartSend */

    uint16_t i = 2000;
    uint8_t  n;
    do {
        n = read_reg(ComIrqReg);
        i--;
    } while (i && !(n & 0x01) && !(n & irq_wait));

    clear_bits(BitFramingReg, 0x80);
    if (i == 0)                                return MFRC_ERR;
    if (read_reg(ErrorReg) & 0x1B)             return MFRC_ERR;

    int status = (n & irq_en & 0x01) ? MFRC_NOTAG : MFRC_OK;

    uint8_t fifo = read_reg(FIFOLevelReg);
    uint8_t last = read_reg(ControlReg) & 0x07;
    if (last) *out_bits = (uint16_t)((fifo - 1) * 8 + last);
    else      *out_bits = (uint16_t)(fifo * 8);
    if (fifo == 0)  fifo = 1;
    if (fifo > 16)  fifo = 16;
    if (fifo > out_buf_max) fifo = out_buf_max;  /* prevent caller overflow */
    for (uint8_t j = 0; j < fifo; j++) out_buf[j] = read_reg(FIFODataReg);
    return status;
}

static int request_a(uint8_t *atqa)
{
    uint16_t back_bits;
    uint8_t  cmd = PICC_REQIDL;

    write_reg(BitFramingReg, 0x07);  /* short frame: only 7 bits transmitted */
    int s = transceive(&cmd, 1, atqa, 2, &back_bits);
    if (s != MFRC_OK)        return MFRC_NOTAG;
    if (back_bits != 0x10)   return MFRC_ERR;
    return MFRC_OK;
}

static int anticoll(uint8_t *uid5)
{
    uint8_t  cmd[2] = { PICC_ANTICOLL, 0x20 };
    uint16_t back_bits;

    write_reg(BitFramingReg, 0x00);
    int s = transceive(cmd, 2, uid5, 5, &back_bits);
    if (s != MFRC_OK) return s;

    uint8_t bcc = (uint8_t)(uid5[0] ^ uid5[1] ^ uid5[2] ^ uid5[3]);
    if (bcc != uid5[4]) return MFRC_BADBCC;
    return MFRC_OK;
}

int mfrc522_read_uid(uint8_t *uid_out, uint8_t *uid_len_out)
{
    uint8_t atqa[2];
    if (request_a(atqa) != MFRC_OK) return MFRC_NOTAG;

    uint8_t buf[5];
    if (anticoll(buf) != MFRC_OK)   return MFRC_ERR;

    /* Cascade tag (0x88) means 7-byte UID — not supported in this MVP. */
    if (buf[0] == 0x88) return MFRC_ERR;

    memcpy(uid_out, buf, 4);
    *uid_len_out = 4;
    return 0;
}

void mfrc522_halt(void)
{
    uint8_t  cmd[2] = { PICC_HALT, 0x00 };
    uint16_t back_bits;
    uint8_t  scratch[16];
    (void)transceive(cmd, 2, scratch, 16, &back_bits);
}
