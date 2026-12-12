#ifndef RMEM_IOCTL_H
#define RMEM_IOCTL_H

#include <linux/ioctl.h>
#define CMD_MAGIC     's'
#define CMD_RESET     _IO(CMD_MAGIC, 1)
#define CMD_GET_SIZE  _IOR(CMD_MAGIC, 2, int)

#endif // RMEM_IOCTL_H