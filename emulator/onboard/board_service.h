#ifndef board_service_h
#define board_service_h

#ifdef __cplusplus
extern "C" {
#endif

#include "rtl_cpu_65816.h"
#include "rtl_model.h"

// Service one actual processor cycle through the production CPU/RTL/MMU and
// onboard memory path. The caller owns both state objects.
void board_service_cpu_cycle(rtl_access_t *cpu, cpld_data_t *cpld);

#ifdef __cplusplus
}
#endif

#endif /* board_service_h */
