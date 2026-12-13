#ifndef VERSION_H
#define VERSION_H

#define FW_NAME     "STM32 DEVICE MANAGER"
#define FW_VERSION  "1.0.0"

/* Build variant: the Makefile's RTOS=1 build defines USE_RTOS. */
#if defined(USE_RTOS) && (USE_RTOS != 0)
#define FW_VARIANT  "FreeRTOS"
#else
#define FW_VARIANT  "bare-metal"
#endif

#endif /* VERSION_H */
