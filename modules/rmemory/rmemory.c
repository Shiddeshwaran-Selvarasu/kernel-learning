#include <linux/module.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>

#include "rmem_ioctl.h"

#define DEVICE_NAME "rmem"
#define CLASS_NAME "rmem"

static int rmem_size = 10;
module_param(rmem_size, int, 0444);
MODULE_PARM_DESC(rmem_size, "Memory size in bytes");

static unsigned int head = 0, tail = 0;
static char *ring_buffer = NULL;
static DEFINE_MUTEX(buffer);
static DECLARE_WAIT_QUEUE_HEAD(rmem_read_wq);

static dev_t rmem_dev_num;
static struct cdev rmem_cdev;
static struct class *rmem_class;
static struct device *rmem_device;

static ssize_t rmem_read (struct file *f, char __user *u, size_t s, loff_t *pos) {
    ssize_t ret = 0;
    if (!s) return 0;
    
    if (mutex_lock_interruptible(&buffer))
        return -ERESTARTSYS;

    while (head == tail) { /* Empty */
        mutex_unlock(&buffer);
        
        if (f->f_flags & O_NONBLOCK) return -EAGAIN;

        if (wait_event_interruptible(rmem_read_wq, head != tail)) return -ERESTARTSYS;
        
        if (mutex_lock_interruptible(&buffer)) return -ERESTARTSYS;
    }

    size_t avail = head - tail;
    size_t n     = min_t(size_t, s, avail);
    size_t off   = tail % rmem_size;
    size_t first = min_t(size_t, n, rmem_size - off);

    if(copy_to_user(u, (ring_buffer + off), first) || copy_to_user(u + first, ring_buffer, n - first)) {
        ret = -EFAULT;
        goto out;
    }

    tail += n;
    ret = n;

out:
    mutex_unlock(&buffer);
    return ret;
}

static ssize_t rmem_write (struct file *f, const char __user *u, size_t s, loff_t *pos) {
    ssize_t ret = 0;
    if (!s) return 0;
    mutex_lock(&buffer);

    if ((head - tail) == rmem_size) { /* Full */
        ret = -ENOSPC;
        goto out;
    }

    if(copy_from_user((ring_buffer + (head % rmem_size)), u, 1)) {
        ret = -EFAULT;
        goto out;
    }

    ++head;
    ret = 1; 

out:
    mutex_unlock(&buffer);
    if (ret > 0) wake_up_interruptible(&rmem_read_wq);
    return ret;
}

static int rmem_open (struct inode *i, struct file *f) {
    return stream_open(i, f);
}

static int rmem_release (struct inode *i, struct file *f) {
    return 0;
}

static long rmem_ioctl (struct file *f, unsigned int cmd, unsigned long arg) {
    long ret = 0;
    mutex_lock(&buffer);

    switch (cmd) {
        case CMD_RESET: 
            {
                head = 0;
                tail = 0;
                pr_info("RMEM: ioctl reset done\n");
                ret = 0;
            }
            break;
        case CMD_GET_SIZE:
            {
                int size = head - tail;
                if (put_user(size, (int __user *)arg)) {
                    ret = -EFAULT;
                    goto out;
                }
                pr_info("RMEM: ioctl get size: %d\n", size);
                ret = 0;
            }
            break;
        default:
            pr_debug("RMEM: ioctl: invalid cmd: %u\n", cmd);
            ret = -ENOTTY;
            break;
    }

out:
    mutex_unlock(&buffer);
    return ret;
}

static const struct file_operations rmem_ops = {
    .owner = THIS_MODULE,
    .read = rmem_read,
    .write = rmem_write,
    .open = rmem_open,
    .release = rmem_release,
    .unlocked_ioctl = rmem_ioctl,
    .compat_ioctl = compat_ptr_ioctl,
};

static int __init memory_init(void) {
    int ret = 0;

    if (rmem_size <= 0) {
        pr_err("RMEM: Invalid memory size: %d, should be greater than zero\n", rmem_size);
        return -EINVAL;
    }

    ring_buffer = kzalloc(rmem_size, GFP_KERNEL);
    if (!ring_buffer) return -ENOMEM;

    /* Dynamically allocate a major and minor number */
    ret = alloc_chrdev_region(&rmem_dev_num, 0, 1, DEVICE_NAME);
    if (ret < 0) goto clean_up;

    /* Initialize and add the character device to the kernel */
    cdev_init(&rmem_cdev, &rmem_ops);
    rmem_cdev.owner = THIS_MODULE;
    ret = cdev_add(&rmem_cdev, rmem_dev_num, 1); // add one char device
    if (ret < 0) goto unregister_cdev;
    
    /* Create the device class in /sys/class/<CLASS_NAME> */
    rmem_class = class_create(CLASS_NAME);
    if (IS_ERR(rmem_class)) {
        ret = PTR_ERR(rmem_class);
        goto cdev_del;
    }

    /* Create the device node -> triggers udev to create /dev/<DEVICE_NAME> */
    rmem_device = device_create(rmem_class, NULL, rmem_dev_num, NULL, DEVICE_NAME);
    if (IS_ERR(rmem_device)) {
        ret = PTR_ERR(rmem_device);
        goto class_destroy;
    }

    pr_info("RMEM: Created /dev/%s (Major: %d, Minor: %d) with size: %d\n", 
        DEVICE_NAME, MAJOR(rmem_dev_num), MINOR(rmem_dev_num), rmem_size);
    return ret;

class_destroy:
    class_destroy(rmem_class);
cdev_del:
    cdev_del(&rmem_cdev);
unregister_cdev:
    unregister_chrdev_region(rmem_dev_num, 1);
clean_up:
    kfree(ring_buffer);
    return ret;
}

static void __exit memory_exit(void) {
    /* Unwind in reverse order of initialization */
    device_destroy(rmem_class, rmem_dev_num);
    class_destroy(rmem_class);
    cdev_del(&rmem_cdev);
    unregister_chrdev_region(rmem_dev_num, 1);
    kfree(ring_buffer);
    pr_info("RMEM: Removed /dev/%s\n", DEVICE_NAME);
}

module_init(memory_init);
module_exit(memory_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Shiddeshwaran S");
MODULE_DESCRIPTION("Small Memory");