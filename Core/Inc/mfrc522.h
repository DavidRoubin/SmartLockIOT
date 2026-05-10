#ifndef MFRC522_H
#define MFRC522_H

#include <stdint.h>

/* Initialise SPI driver, hard-reset MFRC522, configure registers, enable antenna. */
void mfrc522_init(void);

/* Poll for a card. On detection, fills uid_out (≥10 bytes) and *uid_len_out.
 * Returns 0 on success, negative on no-card / read error. Currently supports
 * 4-byte UIDs (Mifare Classic / NTAG with cascade level 1). */
int mfrc522_read_uid(uint8_t *uid_out, uint8_t *uid_len_out);

/* Tell the card to halt so the same UID isn't read repeatedly. */
void mfrc522_halt(void);

#endif /* MFRC522_H */
