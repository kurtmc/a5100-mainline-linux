// SPDX-License-Identifier: GPL-2.0-only
/*
 * Analogue to digital converter of the Sony CXD90014: 12 channels, 10 bits per unit.
 * Registers were worked out from the camera's own firmware. The reference voltage is not known, so the scale
 * makes one count one millivolt. That is enough for resistor-ladder buttons, which only compare readings.
 */
#include <linux/iio/iio.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#define CHANNELS	0x00
#define CONTROL		0x04
#define  CONTROL_START	BIT(0)	/* clears itself */
#define CLOCK		0x08
#define STATUS		0x10
#define  STATUS_BUSY	BIT(0)
#define DATA(ch)	(0x14 + 4 * (ch))
#define SAMPLING	0x44
#define SETTLING	0x48

struct cxd90014_adc {
	void __iomem *regs;
	struct mutex lock;	/* one conversion at a time */
};

static int cxd90014_adc_read_raw(struct iio_dev *iio, const struct iio_chan_spec *chan, int *val, int *val2, long mask)
{
	struct cxd90014_adc *adc = iio_priv(iio);
	u32 status;
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		scoped_guard(mutex, &adc->lock) {
			writew(BIT(chan->channel), adc->regs + CHANNELS);
			writew(CONTROL_START, adc->regs + CONTROL);
			fsleep(100);
			ret = readw_poll_timeout(adc->regs + STATUS, status, !(status & STATUS_BUSY), 100, 20000);
			if (ret)
				return ret;
			*val = readw(adc->regs + DATA(chan->channel)) & 0x3ff;
		}
		return IIO_VAL_INT;
	case IIO_CHAN_INFO_SCALE:
		*val = 1;
		return IIO_VAL_INT;
	default:
		return -EINVAL;
	}
}

static const struct iio_info cxd90014_adc_info = { .read_raw = cxd90014_adc_read_raw };

#define CHANNEL(n) {						\
	.type = IIO_VOLTAGE,					\
	.indexed = 1,						\
	.channel = n,						\
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),		\
	.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE),	\
}

static const struct iio_chan_spec cxd90014_adc_channels[] = {
	CHANNEL(0), CHANNEL(1), CHANNEL(2), CHANNEL(3), CHANNEL(4), CHANNEL(5),
	CHANNEL(6), CHANNEL(7), CHANNEL(8), CHANNEL(9), CHANNEL(10), CHANNEL(11),
};

static int cxd90014_adc_probe(struct platform_device *pdev)
{
	struct cxd90014_adc *adc;
	struct iio_dev *iio;
	int ret;

	iio = devm_iio_device_alloc(&pdev->dev, sizeof(*adc));
	if (!iio)
		return -ENOMEM;
	adc = iio_priv(iio);
	adc->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(adc->regs))
		return PTR_ERR(adc->regs);
	ret = devm_mutex_init(&pdev->dev, &adc->lock);
	if (ret)
		return ret;

	/* The same values as Sony's firmware. */
	writew(1, adc->regs + CLOCK);
	writew(0xfe03, adc->regs + SAMPLING);
	writew(0x2f, adc->regs + SETTLING);

	iio->name = "cxd90014-adc";
	iio->info = &cxd90014_adc_info;
	iio->modes = INDIO_DIRECT_MODE;
	iio->channels = cxd90014_adc_channels;
	iio->num_channels = ARRAY_SIZE(cxd90014_adc_channels);
	return devm_iio_device_register(&pdev->dev, iio);
}

static const struct of_device_id cxd90014_adc_of_match[] = {
	{ .compatible = "sony,cxd90014-adc" },
	{ }
};
MODULE_DEVICE_TABLE(of, cxd90014_adc_of_match);

static struct platform_driver cxd90014_adc_driver = {
	.probe = cxd90014_adc_probe,
	.driver = { .name = "cxd90014-adc", .of_match_table = cxd90014_adc_of_match },
};
module_platform_driver(cxd90014_adc_driver);

MODULE_DESCRIPTION("Sony CXD90014 ADC driver");
MODULE_LICENSE("GPL");
