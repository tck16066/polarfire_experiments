// SPDX-License-Identifier: GPL-2.0-only
/*
 * tkemp-counter.c - platform driver + char device for the tkemp counter AXI slave.
 *
 * Hardware: counter_axi_slave.v @ 0x60020000 (FIC0 slave2), compatible "tkemp,counter".
 *   0x00 COUNTER    RO  reads as BASE + free-running count (1 Hz on top of BASE)
 *   0x04 BASE       RW  base offset; byte-strobed store; sysfs "base" attr (RW) + char write
 *   0x0C HEARTBEAT  RO  increments every ACLK (125 MHz) - liveness
 *
 * Char device /dev/tkemp-counter (misc):
 *   read()   -> COUNTER as decimal ASCII (cat-friendly)
 *   write()  -> BASE from decimal ASCII
 *   ioctl()  -> binary u32 access to COUNTER/BASE/HEARTBEAT
 *   poll()   -> stub; no interrupt source yet (see TODO)
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/poll.h>
#include <linux/wait.h>
#include <linux/slab.h>
#include <linux/kernel.h>
#include <linux/device.h>
#include <linux/sysfs.h>
#include <linux/mod_devicetable.h>
#include <linux/kstrtox.h>
#include <linux/sprintf.h>

#define REG_COUNTER    0x00
#define REG_BASE       0x04
#define REG_HEARTBEAT  0x0C

#define TKEMP_IOC_MAGIC 'k'
#define TKEMP_IOC_GET_COUNTER    _IOR(TKEMP_IOC_MAGIC, 1, u32)
#define TKEMP_IOC_GET_BASE       _IOR(TKEMP_IOC_MAGIC, 2, u32)
#define TKEMP_IOC_SET_BASE       _IOW(TKEMP_IOC_MAGIC, 3, u32)
#define TKEMP_IOC_GET_HEARTBEAT  _IOR(TKEMP_IOC_MAGIC, 4, u32)

struct tkemp_counter {
    void __iomem      *regs;
    struct miscdevice  miscdev;
    wait_queue_head_t  wq;   /* TODO: IRQ handler will wake this */
    /* TODO: int irq; */
};

/* Single counter device in this system. */
static struct tkemp_counter *tkemp_tc;

static ssize_t tkemp_read(struct file *filp, char __user *buf, size_t len, loff_t *ppos)
{
    struct tkemp_counter *tc = filp->private_data;
    char kbuf[16];
    int n;

    /* One-shot (cat-friendly): a read() that always returns >0 never
     * signals EOF, so cat loops forever. Consume-once via the file
     * position: the first read in an open() returns the count, later
     * reads in the same open() return 0. Reopen (or lseek back to 0) to
     * sample again; use ioctl TKEMP_IOC_GET_COUNTER for polling. */
    if (*ppos > 0)
        return 0;

    n = scnprintf(kbuf, sizeof(kbuf), "%u\n", readl(tc->regs + REG_COUNTER));
    if (len < n)
        return -EINVAL;
    if (copy_to_user(buf, kbuf, n))
        return -EFAULT;
    *ppos += n;
    return n;
}

static ssize_t tkemp_write(struct file *filp, const char __user *buf, size_t len, loff_t *ppos)
{
    struct tkemp_counter *tc = filp->private_data;
    char kbuf[16];
    unsigned int val;

    (void)ppos;
    if (len == 0 || len >= sizeof(kbuf))
        return -EINVAL;
    if (copy_from_user(kbuf, buf, len))
        return -EFAULT;
    kbuf[len] = '\0';
    if (kstrtouint(kbuf, 10, &val))
        return -EINVAL;
    writel(val, tc->regs + REG_BASE);
    return len;
}

static long tkemp_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    struct tkemp_counter *tc = filp->private_data;
    u32 val;

    switch (cmd) {
    case TKEMP_IOC_GET_COUNTER:
        val = readl(tc->regs + REG_COUNTER);
        if (copy_to_user((u32 __user *)arg, &val, sizeof(val)))
            return -EFAULT;
        return 0;
    case TKEMP_IOC_GET_BASE:
        val = readl(tc->regs + REG_BASE);
        if (copy_to_user((u32 __user *)arg, &val, sizeof(val)))
            return -EFAULT;
        return 0;
    case TKEMP_IOC_SET_BASE:
        if (copy_from_user(&val, (u32 __user *)arg, sizeof(val)))
            return -EFAULT;
        writel(val, tc->regs + REG_BASE);
        return 0;
    case TKEMP_IOC_GET_HEARTBEAT:
        val = readl(tc->regs + REG_HEARTBEAT);
        if (copy_to_user((u32 __user *)arg, &val, sizeof(val)))
            return -EFAULT;
        return 0;
    default:
        return -ENOTTY;
    }
}

static unsigned int tkemp_poll(struct file *filp, struct poll_table_struct *wait)
{
    /* TODO: no interrupt source yet. When the hardware IRQ is wired:
     *   - request_irq() in probe; handler calls wake_up_interruptible(&tc->wq)
     *   - poll_wait(filp, &tc->wq, wait); here
     *   - return POLLIN when an event is pending.
     * For now there are no events, so report none.
     */
    (void)filp;
    (void)wait;
    return 0;
}

static int tkemp_open(struct inode *inode, struct file *filp)
{
    filp->private_data = tkemp_tc;
    return 0;
}

static int tkemp_release(struct inode *inode, struct file *filp)
{
    return 0;
}

static const struct file_operations tkemp_fops = {
    .owner          = THIS_MODULE,
    .open           = tkemp_open,
    .release        = tkemp_release,
    .read           = tkemp_read,
    .write          = tkemp_write,
    .unlocked_ioctl = tkemp_ioctl,
    .poll           = tkemp_poll,
};

static int tkemp_probe(struct platform_device *pdev)
{
    struct tkemp_counter *tc;
    struct resource *res;
    int ret;

    tc = devm_kzalloc(&pdev->dev, sizeof(*tc), GFP_KERNEL);
    if (!tc)
        return -ENOMEM;

    res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    if (!res) {
        dev_err(&pdev->dev, "no memory resource\n");
        return -EINVAL;
    }
    tc->regs = devm_ioremap_resource(&pdev->dev, res);
    if (IS_ERR(tc->regs))
        return PTR_ERR(tc->regs);

    init_waitqueue_head(&tc->wq);
    /* TODO: request_irq() here once the hardware interrupt is wired. */

    tc->miscdev.minor = MISC_DYNAMIC_MINOR;
    tc->miscdev.name  = "tkemp-counter";
    tc->miscdev.fops  = &tkemp_fops;

    ret = misc_register(&tc->miscdev);
    if (ret) {
        dev_err(&pdev->dev, "misc_register failed: %d\n", ret);
        return ret;
    }

    tkemp_tc = tc;
    platform_set_drvdata(pdev, tc);
    dev_info(&pdev->dev, "tkemp-counter registered (phys 0x%llx)\n", (u64)res->start);
    return 0;
}

static void tkemp_remove(struct platform_device *pdev)
{
    struct tkemp_counter *tc = platform_get_drvdata(pdev);

    /* TODO: free_irq() once the interrupt is wired. */
    misc_deregister(&tc->miscdev);
    tkemp_tc = NULL;
}

/*
 * sysfs: expose COUNTER (read-only) and BASE (read-write) as
 * cat-able attributes at
 * /sys/bus/platform/devices/60020000.tkemp-counter/{counter,base}
 */
static ssize_t counter_show(struct device *dev,
                struct device_attribute *attr, char *buf)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);

    return sysfs_emit(buf, "%u\n", readl(tc->regs + REG_COUNTER));
}
static DEVICE_ATTR_RO(counter);

static ssize_t base_show(struct device *dev,
             struct device_attribute *attr, char *buf)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);

    return sysfs_emit(buf, "%u\n", readl(tc->regs + REG_BASE));
}

static ssize_t base_store(struct device *dev,
              struct device_attribute *attr,
              const char *buf, size_t count)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);
    unsigned int val;

    if (kstrtouint(buf, 10, &val))
        return -EINVAL;
    writel(val, tc->regs + REG_BASE);
    return count;
}
static DEVICE_ATTR_RW(base);

static struct attribute *tkemp_counter_attrs[] = {
    &dev_attr_counter.attr,
    &dev_attr_base.attr,
    NULL,
};

static const struct attribute_group tkemp_counter_group = {
    .attrs = tkemp_counter_attrs,
};

static const struct attribute_group *tkemp_counter_groups[] = {
    &tkemp_counter_group,
    NULL,
};

static const struct of_device_id tkemp_of_match[] = {
    { .compatible = "tkemp,counter" },
    { /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, tkemp_of_match);

static struct platform_driver tkemp_driver = {
    .probe  = tkemp_probe,
    .remove = tkemp_remove,   /* void in 6.18 */
    .driver = {
        .name           = "tkemp-counter",
        .of_match_table = tkemp_of_match,
        .dev_groups     = tkemp_counter_groups,
    },
};

module_platform_driver(tkemp_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("tkemp counter AXI slave: char device for COUNTER/BASE/HEARTBEAT");