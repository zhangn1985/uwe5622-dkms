#ifndef __WCN_FIRMWARE_H__
#define __WCN_FIRMWARE_H__

#include <linux/types.h>

struct device;

#define WCN_FW_NAME "wcnmodem.bin"

int wcn_download_firmware(struct device *dev, const char *firmware_name,
			 void *write_buffer);

#endif
