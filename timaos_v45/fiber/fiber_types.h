#ifndef TIMA_FIBER_TYPES_H
#define TIMA_FIBER_TYPES_H

/* Match TIMA's bool_t without depending on system/types.h. */
typedef unsigned char bool_t;

#ifndef TRUE
#define TRUE 1
#endif

#ifndef FALSE
#define FALSE 0
#endif

#endif /* TIMA_FIBER_TYPES_H */
