// SPDX-License-Identifier: GPL-2.0-only
/*
 * tkemp-counter.c - platform driver + char device for the tkemp counter AXI slave.
 *
 * Hardware: counter_axi_slave.v @ 0x60020000 (FIC0 slave2), compatible "tkemp,counter".
 *   0x00 COUNTER    RO  reads as BASE + free-running count (1 Hz on top of BASE)
 *   0x04 BASE       RW  base offset; byte-strobed store; sysfs "base" attr (RW) + char write
 *   0x08 IRQ_STATUS RO  1 = increment pending since last W1C; write 1 clears (W1C)
 *   0x0C HEARTBEAT  RO  increments every ACLK (125 MHz) - liveness
 *   0x10-0x20 MBX0..MBX4  RW  general-purpose debug mailboxes (sysfs mbx0..mbx4)
 *
 * Char device /dev/tkemp-counter (misc):
 *   read()   -> COUNTER as decimal ASCII (cat-friendly)
 *   write()  -> BASE from decimal ASCII
 *   ioctl()  -> binary u32 access to COUNTER/BASE/HEARTBEAT
 *   poll()   -> EPOLLIN|EPOLLRDNORM while an increment is pending (IRQ-driven)
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/poll.h>
#include <linux/interrupt.h>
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
#define REG_IRQ_STATUS 0x08
#define REG_HEARTBEAT  0x0C
#define REG_MBX0       0x10
#define REG_MBX1       0x14
#define REG_MBX2       0x18
#define REG_MBX3       0x1C
#define REG_MBX4       0x20

#define TKEMP_IOC_MAGIC 'k'
#define TKEMP_IOC_GET_COUNTER    _IOR(TKEMP_IOC_MAGIC, 1, u32)
#define TKEMP_IOC_GET_BASE       _IOR(TKEMP_IOC_MAGIC, 2, u32)
#define TKEMP_IOC_SET_BASE       _IOW(TKEMP_IOC_MAGIC, 3, u32)
#define TKEMP_IOC_GET_HEARTBEAT  _IOR(TKEMP_IOC_MAGIC, 4, u32)

struct tkemp_counter {
    void __iomem      *regs;
    struct miscdevice  miscdev;
    wait_queue_head_t  wq;   /* woken by the IRQ handler on each increment */
    int                irq;
    atomic_t           irq_event; /* set by IRQ, cleared when counter is consumed */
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
    atomic_set(&tc->irq_event, 0);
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
        atomic_set(&tc->irq_event, 0);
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

/*
 * IRQ handler. The hardware IRQ is a held level: pending is set on each 1 Hz
 * increment and cleared by W1C to 0x08. Acknowledging by writing 1 deasserts
 * the line so the next increment can trigger again. If another tick lands
 * before the clear takes effect, the RTL's set-dominates-clear re-sets
 * pending and the line stays high - no increment is lost; at most events
 * coalesce (read() returns the current count; userspace computes deltas).
 */
static irqreturn_t tkemp_irq_handler(int irq, void *dev_id)
{
    struct tkemp_counter *tc = dev_id;

    atomic_set(&tc->irq_event, 1);
    writel(1, tc->regs + REG_IRQ_STATUS);
    wake_up_interruptible(&tc->wq);
    return IRQ_HANDLED;
}

static unsigned int tkemp_poll(struct file *filp, struct poll_table_struct *wait)
{
    struct tkemp_counter *tc = filp->private_data;
    unsigned int mask = 0;

    poll_wait(filp, &tc->wq, wait);
    /* The handler sets this software event before W1C clears the hardware
     * pending bit, so poll() must not test the cleared hardware bit. */
    if (atomic_read(&tc->irq_event))
        mask = EPOLLIN | EPOLLRDNORM;
    return mask;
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
    atomic_set(&tc->irq_event, 0);

    tc->irq = platform_get_irq(pdev, 0);
    if (tc->irq < 0) {
        dev_err(&pdev->dev, "no interrupt resource (%d)\n", tc->irq);
        return tc->irq;
    }
    ret = request_irq(tc->irq, tkemp_irq_handler, 0, "tkemp-counter", tc);
    if (ret) {
        dev_err(&pdev->dev, "request_irq(%d) failed: %d\n", tc->irq, ret);
        return ret;
    }

    tc->miscdev.minor = MISC_DYNAMIC_MINOR;
    tc->miscdev.name  = "tkemp-counter";
    tc->miscdev.fops  = &tkemp_fops;

    ret = misc_register(&tc->miscdev);
    if (ret) {
        dev_err(&pdev->dev, "misc_register failed: %d\n", ret);
        free_irq(tc->irq, tc);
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

    free_irq(tc->irq, tc);
    misc_deregister(&tc->miscdev);
    tkemp_tc = NULL;
}

/*
 * sysfs: expose COUNTER (read-only), BASE (read-write) and the five debug
 * mailboxes (read-write, hex I/O) as cat-able attributes at
 * /sys/bus/platform/devices/60020000.tkemp-counter/{counter,base,mbx0..mbx4}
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

static ssize_t mbx0_show(struct device *dev,
             struct device_attribute *attr, char *buf)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);

    return sysfs_emit(buf, "0x%08x\n", readl(tc->regs + REG_MBX0));
}

static ssize_t mbx0_store(struct device *dev,
              struct device_attribute *attr,
              const char *buf, size_t count)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);
    unsigned int val;

    if (kstrtouint(buf, 0, &val))
        return -EINVAL;
    writel(val, tc->regs + REG_MBX0);
    return count;
}
static DEVICE_ATTR_RW(mbx0);

static ssize_t mbx1_show(struct device *dev,
             struct device_attribute *attr, char *buf)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);

    return sysfs_emit(buf, "0x%08x\n", readl(tc->regs + REG_MBX1));
}

static ssize_t mbx1_store(struct device *dev,
              struct device_attribute *attr,
              const char *buf, size_t count)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);
    unsigned int val;

    if (kstrtouint(buf, 0, &val))
        return -EINVAL;
    writel(val, tc->regs + REG_MBX1);
    return count;
}
static DEVICE_ATTR_RW(mbx1);

static ssize_t mbx2_show(struct device *dev,
             struct device_attribute *attr, char *buf)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);

    return sysfs_emit(buf, "0x%08x\n", readl(tc->regs + REG_MBX2));
}

static ssize_t mbx2_store(struct device *dev,
              struct device_attribute *attr,
              const char *buf, size_t count)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);
    unsigned int val;

    if (kstrtouint(buf, 0, &val))
        return -EINVAL;
    writel(val, tc->regs + REG_MBX2);
    return count;
}
static DEVICE_ATTR_RW(mbx2);

static ssize_t mbx3_show(struct device *dev,
             struct device_attribute *attr, char *buf)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);

    return sysfs_emit(buf, "0x%08x\n", readl(tc->regs + REG_MBX3));
}

static ssize_t mbx3_store(struct device *dev,
              struct device_attribute *attr,
              const char *buf, size_t count)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);
    unsigned int val;

    if (kstrtouint(buf, 0, &val))
        return -EINVAL;
    writel(val, tc->regs + REG_MBX3);
    return count;
}
static DEVICE_ATTR_RW(mbx3);

static ssize_t mbx4_show(struct device *dev,
             struct device_attribute *attr, char *buf)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);

    return sysfs_emit(buf, "0x%08x\n", readl(tc->regs + REG_MBX4));
}

static ssize_t mbx4_store(struct device *dev,
              struct device_attribute *attr,
              const char *buf, size_t count)
{
    struct tkemp_counter *tc = dev_get_drvdata(dev);
    unsigned int val;

    if (kstrtouint(buf, 0, &val))
        return -EINVAL;
    writel(val, tc->regs + REG_MBX4);
    return count;
}
static DEVICE_ATTR_RW(mbx4);

static struct attribute *tkemp_counter_attrs[] = {
    &dev_attr_counter.attr,
    &dev_attr_base.attr,
    &dev_attr_mbx0.attr,
    &dev_attr_mbx1.attr,
    &dev_attr_mbx2.attr,
    &dev_attr_mbx3.attr,
    &dev_attr_mbx4.attr,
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
MODULE_DESCRIPTION("tkemp counter AXI slave: char device + sysfs for COUNTER/BASE/IRQ_STATUS/HEARTBEAT/MBX0-4");