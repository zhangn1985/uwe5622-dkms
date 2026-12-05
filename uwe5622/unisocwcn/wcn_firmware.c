// SPDX-License-Identifier: GPL-2.0
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <marlin_platform.h>
#include <wcn_bus.h>
#include <wcn_firmware.h>

#include "platform/mdbg_type.h"
#include "include/wcn_glb.h"

#define IMG_HEAD_MAGIC "WCNM"
#define IMG_HEAD_MAGIC_COMBINE "WCNE"

#define IMG_MARLIN3_AA_TAG "30AA"
#define IMG_MARLIN3_AB_TAG "30AB"
#define IMG_MARLIN3_AC_TAG "30AC"
#define IMG_MARLIN3_AD_TAG "30AD"

#define IMG_MARLIN3L_AA_TAG "3LAA"
#define IMG_MARLIN3L_AB_TAG "3LAB"
#define IMG_MARLIN3L_AC_TAG "3LAC"
#define IMG_MARLIN3L_AD_TAG "3LAD"

#define IMG_MARLIN3E_AA_TAG "3EAA"
#define IMG_MARLIN3E_AB_TAG "3EAB"
#define IMG_MARLIN3E_AC_TAG "3EAC"
#define IMG_MARLIN3E_AD_TAG "3EAD"

#define marlin_firmware_get_combin_info(buffer) \
		(struct combin_img_info *)(buffer + sizeof(struct head))

#define bin_magic_is(data, magic_tag) \
	!strncmp(((struct head *)data)->magic, magic_tag, strlen(magic_tag))

#define marlin_fw_get_img_count(img) (((struct head *)img)->img_count)

struct head {
	char magic[4];
	unsigned int version;
	unsigned int img_count;
};

struct imageinfo {
	char tag[4];
	unsigned int offset;
	unsigned int size;
};

struct combin_img_info {
	unsigned int addr;
	unsigned int offset;
	unsigned int size;
};

struct marlin_firmware {
	const u8 *data;
	size_t size;
	bool is_from_fs;
	const void *priv;
};

static char functionmask[8];

static const struct imageinfo *marlin_imageinfo_get_from_data(const char *tag,
		const void *data)
{
	const struct imageinfo *imageinfo;
	int imageinfo_count;
	int i;

	imageinfo = (struct imageinfo *)(data + sizeof(struct head));
	imageinfo_count = marlin_fw_get_img_count(data);

	for (i = 0; i < imageinfo_count; i++)
		if (!strncmp(imageinfo[i].tag, tag, 4))
			return &imageinfo[i];
	return NULL;
}

static const struct imageinfo *marlin_judge_images(const unsigned char *buffer)
{
	unsigned long chip_id;
	const struct imageinfo *image_info;

	chip_id = marlin_get_wcn_chipid();
	if (buffer == NULL)
		return NULL;

	switch (chip_id) {
	case MARLIN3_AA_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3_AA_TAG, buffer);
	case MARLIN3_AB_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3_AB_TAG, buffer);
	case MARLIN3_AC_CHIPID:
	case MARLIN3_AD_CHIPID:
		image_info = marlin_imageinfo_get_from_data(IMG_MARLIN3_AC_TAG, buffer);
		if (image_info) {
			WCN_INFO("%s find %s tag\n", __func__, IMG_MARLIN3_AC_TAG);
			return image_info;
		}
		return marlin_imageinfo_get_from_data(IMG_MARLIN3_AD_TAG, buffer);
	case MARLIN3L_AA_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3L_AA_TAG, buffer);
	case MARLIN3L_AB_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3L_AB_TAG, buffer);
	case MARLIN3L_AC_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3L_AC_TAG, buffer);
	case MARLIN3L_AD_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3L_AD_TAG, buffer);
	case MARLIN3E_AA_CHIPID:
	case MARLIN3E_AB_CHIPID:
		image_info = marlin_imageinfo_get_from_data(IMG_MARLIN3E_AA_TAG, buffer);
		if (image_info) {
			WCN_INFO("%s find %s tag\n", __func__, IMG_MARLIN3E_AA_TAG);
			return image_info;
		}
		return marlin_imageinfo_get_from_data(IMG_MARLIN3E_AB_TAG, buffer);
	case MARLIN3E_AC_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3E_AC_TAG, buffer);
	case MARLIN3E_AD_CHIPID:
		return marlin_imageinfo_get_from_data(IMG_MARLIN3E_AD_TAG, buffer);
	default:
		WCN_INFO("%s Cannot find Chip Firmware\n", __func__);
		break;
	}
	return NULL;
}

static int sprdwcn_bus_direct_write_dispack(unsigned int addr, const void *buf,
		size_t buf_size, size_t packet_max_size)
{
	int ret = 0;
	size_t offset = 0;
	size_t temp_size;
	void *temp_buff;

	if (!packet_max_size)
		return -EINVAL;

	temp_buff = kmalloc(packet_max_size, GFP_KERNEL);
	if (!temp_buff)
		return -ENOMEM;

	while (offset < buf_size) {
		temp_size = min(packet_max_size, buf_size - offset);
		memcpy(temp_buff, (const char *)buf + offset, temp_size);
		ret = sprdwcn_bus_direct_write(addr + offset, temp_buff,
					       temp_size);
		if (ret < 0)
			break;
		offset += temp_size;
	}
	if (ret < 0)
		WCN_ERR(" %s: dt write error:%d\n", __func__, ret);
	kfree(temp_buff);
	return ret;
}

static int marlin_request_firmware(struct marlin_firmware **mfirmware_p,
		struct device *dev, const char *firmware_name)
{
	struct marlin_firmware *mfirmware;
	const struct firmware *firmware;
	int ret;

	*mfirmware_p = NULL;
	mfirmware = kmalloc_obj(struct marlin_firmware, GFP_KERNEL);
	if (!mfirmware)
		return -ENOMEM;
	if (firmware_name[0] == '/') {
		dev_err(dev, "firmware name must be relative: %s\n", firmware_name);
		kfree(mfirmware);
		return -EINVAL;
	}
	ret = request_firmware(&firmware, firmware_name, dev);
	if (ret) {
		kfree(mfirmware);
		return ret;
	}
	mfirmware->priv = firmware;
	mfirmware->data = firmware->data;
	mfirmware->size = firmware->size;
	mfirmware->is_from_fs = true;

	if (mfirmware->size < sizeof(functionmask)) {
		release_firmware(mfirmware->priv);
		kfree(mfirmware);
		return -EINVAL;
	}
	memcpy(functionmask, mfirmware->data, 8);
	if ((functionmask[0] == 0x00) && (functionmask[1] == 0x00)) {
		mfirmware->data += 8;
		mfirmware->size -= 8;
	} else {
		functionmask[7] = 0;
	}

	*mfirmware_p = mfirmware;
	return 0;
}

static int marlin_firmware_parse_image(struct marlin_firmware *mfirmware)
{
	if (mfirmware->size < sizeof(struct head))
		return -EINVAL;

	if (bin_magic_is(mfirmware->data, IMG_HEAD_MAGIC)) {
		const struct imageinfo *info;
		unsigned int count = marlin_fw_get_img_count(mfirmware->data);

		if (count > (mfirmware->size - sizeof(struct head)) /
			    sizeof(struct imageinfo))
			return -EINVAL;

		WCN_INFO("%s imagepack is %s type,need parse it\n",
			 __func__, IMG_HEAD_MAGIC);
		info = marlin_judge_images(mfirmware->data);
		if (!info) {
			WCN_ERR("marlin:%s imginfo is NULL\n", __func__);
			return -1;
		}
		if (mfirmware->is_from_fs &&
		    (info->offset > mfirmware->size ||
		     info->size > mfirmware->size - info->offset))
			return -EINVAL;
		mfirmware->size = info->size;
		mfirmware->data += info->offset;
	} else if (bin_magic_is(mfirmware->data, IMG_HEAD_MAGIC_COMBINE)) {
		unsigned int img_count, index;
		const struct combin_img_info *img_info;
		size_t img_real_size = 0;

		WCN_INFO("%s imagepack is %s type,need parse it\n",
			 __func__, IMG_HEAD_MAGIC_COMBINE);

		img_count = marlin_fw_get_img_count(mfirmware->data);
		if (!img_count || img_count >
		    (mfirmware->size - sizeof(struct head)) / sizeof(*img_info))
			return -EINVAL;
		img_info = marlin_firmware_get_combin_info(mfirmware->data);

		for (index = 0; index < img_count; index++) {
			if (img_info[index].offset > mfirmware->size ||
			    img_info[index].size >
				mfirmware->size - img_info[index].offset)
				return -EINVAL;
			img_real_size = max(img_real_size,
				(size_t)img_info[index].offset + img_info[index].size);
		}
		mfirmware->size = img_real_size;
	}

	return 0;
}

static int marlin_firmware_write(struct marlin_firmware *mfirmware)
{
	int i = 0;
	int combin_img_count;
	const struct combin_img_info *imginfoe;
	int err;

	if (mfirmware->size < sizeof(struct head))
		return -EINVAL;

	if (bin_magic_is(mfirmware->data, IMG_HEAD_MAGIC_COMBINE)) {
		WCN_INFO("marlin %s imagepack is WCNE type,need parse it\n",
			__func__);

		combin_img_count = marlin_fw_get_img_count(mfirmware->data);
		if (combin_img_count <= 0 || combin_img_count >
		    (mfirmware->size - sizeof(struct head)) / sizeof(*imginfoe))
			return -EINVAL;
		imginfoe = marlin_firmware_get_combin_info(mfirmware->data);

		for (i = 0; i < combin_img_count; i++) {
			if (imginfoe[i].offset > mfirmware->size ||
			    imginfoe[i].size > mfirmware->size - imginfoe[i].offset) {
				WCN_ERR("%s memory crossover\n", __func__);
				return -1;
			}
			err = sprdwcn_bus_direct_write_dispack(imginfoe[i].addr,
					mfirmware->data + imginfoe[i].offset,
					imginfoe[i].size, PACKET_SIZE);
			if (err) {
				WCN_ERR("%s download error\n", __func__);
				return -1;
			}
		}
	} else {
		err = sprdwcn_bus_direct_write_dispack(CP_START_ADDR,
				mfirmware->data, mfirmware->size, PACKET_SIZE);
		if (err) {
			WCN_ERR("%s download error\n", __func__);
			return -1;
		}
	}
	WCN_INFO("combin_img %d %s finish and successful\n", i, __func__);
	return 0;
}

static void marlin_release_firmware(struct marlin_firmware *mfirmware)
{
	if (mfirmware) {
		if (mfirmware->is_from_fs)
			release_firmware(mfirmware->priv);
		kfree(mfirmware);
	}
}

int wcn_download_firmware(struct device *dev, const char *firmware_name)
{
	int ret;
	struct marlin_firmware *mfirmware;

	ret = marlin_request_firmware(&mfirmware, dev, firmware_name);
	if (ret) {
		WCN_ERR("%s request firmware error\n", __func__);
		goto out;
	}
	ret = marlin_firmware_parse_image(mfirmware);
	if (ret) {
		WCN_ERR("%s firmware parse AA\\AB error\n", __func__);
		goto out;
	}

	ret = marlin_firmware_write(mfirmware);
	if (ret)
		WCN_ERR("%s firmware write error\n", __func__);

out:
	marlin_release_firmware(mfirmware);
	return ret;
}
EXPORT_SYMBOL_GPL(wcn_download_firmware);

MODULE_LICENSE("GPL");
MODULE_FIRMWARE(WCN_FW_NAME);
