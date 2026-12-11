#ifndef TIMA_MASS_MAL_H
#define TIMA_MASS_MAL_H

#include "types.h"

#define MAL_OK 0
#define MAL_FAIL 1
#define MAL_NO_MOUNT 2
#define LUN_NOT_FOUND UINT8_MAX

// Set to 0 at build time to remove the last-read sector cache.
#ifndef MAL_ENABLE_SECTOR_CACHE
#define MAL_ENABLE_SECTOR_CACHE 1
#endif

// Reset the MAL cache during device startup. Initialize backend media with MAL_Init().
void MAL_Init_All(void);
uint16_t MAL_Init(uint8_t lun);
uint16_t MAL_IsMount(uint8_t lun);
uint16_t MAL_GetStatus(uint8_t lun);

// Offsets and lengths are in bytes. Serialize calls to the same backend, including
// media initialization. Backend callbacks may block; these APIs are not for IRQs.
uint16_t MAL_Write(uint8_t lun, uint64_t offset, uint8_t * buffer, uint16_t length);
uint16_t MAL_Read(uint8_t lun, uint64_t offset, uint8_t * buffer, uint16_t length);

uint8_t MAL_GetLun(const char * name);
uint32_t MAL_GetTotalLun(void);
uint32_t MAL_GetBlockCount(uint8_t lun);
uint32_t MAL_GetBlockSize(uint8_t lun);

// Inquiry data and names are owned by the driver and must not be modified.
uint8_t * MAL_RetrieveInquiryData(uint8_t lun);
const char * MAL_RetrieveVolumeName(uint8_t lun);

#endif // TIMA_MASS_MAL_H
