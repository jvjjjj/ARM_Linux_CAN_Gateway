// SPDX-License-Identifier: GPL-2.0
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/version.h>

#include "edge_hw_ioctl.h"

#define EDGE_HW_DEV_NAME   "edge_hw"
#define EDGE_HW_CLASS_NAME "edge_hw_cls"

/*
 * TODO(v2.0): Upgrade to platform_driver matched via Device Tree ("demo,edge-hw"),
 * add timer_list + workqueue for simulated hardware interrupts, wait_queue + poll()
 * for epoll wakeup, and sysfs attributes for live inspection.
 */

struct edge_hw_dev {
    dev_t devt;
    struct cdev cdev;
    struct class *cls;
    struct device *dev;
    struct mutex lock;
    struct edge_hw_status status;
};

static struct edge_hw_dev g_edge_dev;

static int edge_hw_open(struct inode *inode, struct file *filp)
{
    filp->private_data = &g_edge_dev;
    return 0;
}

static int edge_hw_release(struct inode *inode, struct file *filp)
{
    return 0;
}

static ssize_t edge_hw_read(struct file *filp, char __user *buf,
                            size_t count, loff_t *ppos)
{
    struct edge_hw_dev *edev = filp->private_data;
    struct edge_hw_status snap;
    size_t len = sizeof(snap);

    if (*ppos >= len)
        return 0;

    if (count < len)
        return -EINVAL;

    mutex_lock(&edev->lock);
    snap = edev->status;
    mutex_unlock(&edev->lock);

    if (copy_to_user(buf, &snap, len))
        return -EFAULT;

    *ppos += len;
    return len;
}

static loff_t edge_hw_llseek(struct file *filp, loff_t off, int whence)
{
    loff_t newpos = 0;

    switch (whence) {
    case SEEK_SET:
        newpos = off;
        break;
    case SEEK_CUR:
        newpos = filp->f_pos + off;
        break;
    case SEEK_END:
        newpos = (loff_t)sizeof(struct edge_hw_status) + off;
        break;
    default:
        return -EINVAL;
    }

    if (newpos < 0 || newpos > (loff_t)sizeof(struct edge_hw_status))
        return -EINVAL;

    filp->f_pos = newpos;
    return newpos;
}

static long edge_hw_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    struct edge_hw_dev *edev = filp->private_data;
    edge_u32_t val = 0;

    if (_IOC_TYPE(cmd) != EDGE_HW_IOC_MAGIC)
        return -ENOTTY;

    switch (cmd) {
    case EDGE_HW_IOC_SET_THRESHOLD:
        if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
            return -EFAULT;
        mutex_lock(&edev->lock);
        edev->status.threshold = val;
        mutex_unlock(&edev->lock);
        pr_info("edge_hw: threshold updated to %u\n", val);
        break;

    case EDGE_HW_IOC_TRIGGER_ALARM:
        if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
            return -EFAULT;
        mutex_lock(&edev->lock);
        edev->status.alarm_count++;
        edev->status.last_fault_can_id = val;
        mutex_unlock(&edev->lock);
        pr_info("edge_hw: alarm triggered! fault_can_id=0x%x total=%u\n",
                val, edev->status.alarm_count);
        break;

    case EDGE_HW_IOC_RESET_STATS:
        mutex_lock(&edev->lock);
        edev->status.alarm_count = 0;
        edev->status.last_fault_can_id = 0;
        mutex_unlock(&edev->lock);
        pr_info("edge_hw: alarm stats reset\n");
        break;

    default:
        return -ENOTTY;
    }

    return 0;
}

static const struct file_operations edge_hw_fops = {
    .owner          = THIS_MODULE,
    .open           = edge_hw_open,
    .release        = edge_hw_release,
    .llseek         = edge_hw_llseek,
    .read           = edge_hw_read,
    .unlocked_ioctl = edge_hw_ioctl,
};

static int __init edge_hw_init(void)
{
    int ret;

    mutex_init(&g_edge_dev.lock);
    g_edge_dev.status.threshold = 3000;
    g_edge_dev.status.alarm_count = 0;
    g_edge_dev.status.last_fault_can_id = 0;

    ret = alloc_chrdev_region(&g_edge_dev.devt, 0, 1, EDGE_HW_DEV_NAME);
    if (ret < 0) {
        pr_err("edge_hw: alloc_chrdev_region failed (%d)\n", ret);
        return ret;
    }

    cdev_init(&g_edge_dev.cdev, &edge_hw_fops);
    g_edge_dev.cdev.owner = THIS_MODULE;
    ret = cdev_add(&g_edge_dev.cdev, g_edge_dev.devt, 1);
    if (ret < 0) {
        pr_err("edge_hw: cdev_add failed (%d)\n", ret);
        goto err_unreg;
    }

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    g_edge_dev.cls = class_create(EDGE_HW_CLASS_NAME);
#else
    g_edge_dev.cls = class_create(THIS_MODULE, EDGE_HW_CLASS_NAME);
#endif
    if (IS_ERR(g_edge_dev.cls)) {
        ret = PTR_ERR(g_edge_dev.cls);
        pr_err("edge_hw: class_create failed (%d)\n", ret);
        goto err_cdev;
    }

    g_edge_dev.dev = device_create(g_edge_dev.cls, NULL, g_edge_dev.devt,
                                   NULL, EDGE_HW_DEV_NAME);
    if (IS_ERR(g_edge_dev.dev)) {
        ret = PTR_ERR(g_edge_dev.dev);
        pr_err("edge_hw: device_create failed (%d)\n", ret);
        goto err_class;
    }

    pr_info("edge_hw: loaded (/dev/%s, major=%d, minor=%d)\n",
            EDGE_HW_DEV_NAME, MAJOR(g_edge_dev.devt), MINOR(g_edge_dev.devt));
    return 0;

err_class:
    class_destroy(g_edge_dev.cls);
err_cdev:
    cdev_del(&g_edge_dev.cdev);
err_unreg:
    unregister_chrdev_region(g_edge_dev.devt, 1);
    return ret;
}

static void __exit edge_hw_exit(void)
{
    device_destroy(g_edge_dev.cls, g_edge_dev.devt);
    class_destroy(g_edge_dev.cls);
    cdev_del(&g_edge_dev.cdev);
    unregister_chrdev_region(g_edge_dev.devt, 1);
    pr_info("edge_hw: unloaded\n");
}

module_init(edge_hw_init);
module_exit(edge_hw_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Wang Zheng");
MODULE_DESCRIPTION("Virtual Edge Hardware Char Driver for ARM64 CAN-IP Gateway");
