#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/*
 * FreeRTOS configuration for the STM32F446RE (Cortex-M4F, 180 MHz).
 *
 * Interrupt priorities (4 bits, 0 = most urgent; see drivers/nvic.h):
 *
 *     0..4   not used; would be above the kernel and could not call
 *            FreeRTOS APIs (none of our ISRs need that)
 *     5      configMAX_SYSCALL_INTERRUPT_PRIORITY: BASEPRI value used by
 *            kernel critical sections
 *     6      USART2 + DMA1 streams 5/6 (IRQ_PRIO_COMM)   -> may use FromISR
 *     8      TIM6 (IRQ_PRIO_TIMER)                       -> may use FromISR
 *     15     SysTick + PendSV (kernel)
 *
 * SysTick is shared: drivers/systick.c keeps its 1 ms millisecond counter
 * and calls systick_tick_hook(), which runs the kernel tick once the
 * scheduler has started.
 */

#include <stdint.h>

extern uint32_t SystemCoreClock;

/* Scheduler */
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1
#define configCPU_CLOCK_HZ                      (SystemCoreClock)
#define configTICK_RATE_HZ                      1000U
#define configMAX_PRIORITIES                    6
#define configMINIMAL_STACK_SIZE                160U        /* words */
#define configMAX_TASK_NAME_LEN                 12
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           0
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_QUEUE_SETS                    0
#define configUSE_NEWLIB_REENTRANT              0
#define configENABLE_BACKWARD_COMPATIBILITY     0
#define configUSE_MINI_LIST_ITEM                1
#define configSTACK_DEPTH_TYPE                  uint32_t
#define configMESSAGE_BUFFER_LENGTH_TYPE        size_t
#define configUSE_CO_ROUTINES                   0
#define configUSE_TIMERS                        0
#define configUSE_EVENT_GROUPS                  0
#define configUSE_STREAM_BUFFERS                0

/* Memory: everything is created once at start-up from heap_4 */
#define configSUPPORT_STATIC_ALLOCATION         0
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configTOTAL_HEAP_SIZE                   (16U * 1024U)
#define configAPPLICATION_ALLOCATED_HEAP        0

/* Hooks */
#define configUSE_IDLE_HOOK                     1   /* WFI + CPU load (perf.c) */
#define configUSE_TICK_HOOK                     0
#define configUSE_MALLOC_FAILED_HOOK            1
/* Method 1 (SP check at each switch) only: method 2 reads a pattern at
   the bottom of the stack, which is inside the MPU task guard. */
#define configCHECK_FOR_STACK_OVERFLOW          1
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0

/* Run-time statistics: per-task CPU time from the 1 MHz TIM2 counter,
   extended to 64 bits so percentages stay right past the 71-minute wrap. */
#define configGENERATE_RUN_TIME_STATS           1
#define configRUN_TIME_COUNTER_TYPE             uint64_t
#define configUSE_TRACE_FACILITY                1
#define configUSE_STATS_FORMATTING_FUNCTIONS    0
#define configRECORD_STACK_HIGH_ADDRESS         1
extern uint64_t rtos_runtime_us(void);
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS()    /* TIM2 already running */
#define portGET_RUN_TIME_COUNTER_VALUE()        rtos_runtime_us()

/* Every switch: count it and move the MPU stack guard to the bottom of
   the incoming task's stack (rtos/main_rtos.c). */
extern void rtos_task_switched_in(const void *stack_bottom);
#define traceTASK_SWITCHED_IN()                 rtos_task_switched_in(pxCurrentTCB->pxStack)

/* Cortex-M interrupt priorities, in the 8-bit form the core uses */
#define configPRIO_BITS                         4
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY         15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY    5
#define configKERNEL_INTERRUPT_PRIORITY \
    (configLIBRARY_LOWEST_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY \
    (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))

/* Assertions: log, report on the console and reset (rtos/main_rtos.c) */
extern void rtos_assert_failed(const char *file, int line);
#define configASSERT(x) \
    do { if ((x) == 0) { rtos_assert_failed(__FILE__, __LINE__); } } while (0)

/* Optional API functions */
#define INCLUDE_vTaskPrioritySet                0
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTaskAbortDelay                 0
#define INCLUDE_xTaskGetHandle                  0
#define INCLUDE_xTaskResumeFromISR              0

/* Kernel exception handlers take the CMSIS vector names. SysTick_Handler
   stays in drivers/systick.c, which calls xPortSysTickHandler(). */
#define vPortSVCHandler     SVC_Handler
#define xPortPendSVHandler  PendSV_Handler

#endif /* FREERTOS_CONFIG_H */
