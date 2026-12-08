#ifndef EDGE_HW_IOCTL_H
#define EDGE_HW_IOCTL_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
typedef __u32 edge_u32_t;
#else
#include <sys/ioctl.h>
#include <stdint.h>
typedef uint32_t edge_u32_t;
#endif

/**
 * Shared status structure between kernel driver (/dev/edge_hw) and user space.
 */
struct edge_hw_status {
    edge_u32_t threshold;          /* Current alarm threshold */
    edge_u32_t alarm_count;        /* Total triggered alarms */
    edge_u32_t last_fault_can_id;  /* Last CAN ID that triggered an alarm */
};

#define EDGE_HW_IOC_MAGIC 'E'

/* Set alarm threshold (argument: uint32_t) */
#define EDGE_HW_IOC_SET_THRESHOLD _IOW(EDGE_HW_IOC_MAGIC, 1, edge_u32_t)

/* Trigger an alarm with fault CAN ID (argument: uint32_t) */
#define EDGE_HW_IOC_TRIGGER_ALARM _IOW(EDGE_HW_IOC_MAGIC, 2, edge_u32_t)

/* Reset alarm statistics */
#define EDGE_HW_IOC_RESET_STATS   _IO(EDGE_HW_IOC_MAGIC, 3)

#endif /* EDGE_HW_IOCTL_H */
