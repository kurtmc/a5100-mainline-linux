// SPDX-License-Identifier: GPL-2.0-only
/* One 32-pin GPIO bank of the Sony CXD90014. */
#include <linux/gpio/driver.h>
#include <linux/gpio/generic.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#define DIR	0x00	/* 1 = output */
#define RDATA	0x10
#define INEN	0x20	/* input buffer enable, a pin reads 0 without it */
#define WDATA	0x40
#define SET	0x04	/* each register has set and clear aliases */
#define CLR	0x08

struct cxd90014_gpio {
	struct gpio_generic_chip chip;
	void __iomem *regs;
	int (*input)(struct gpio_chip *gc, unsigned int pin);
};

static int cxd90014_gpio_input(struct gpio_chip *gc, unsigned int pin)
{
	struct cxd90014_gpio *priv = gpiochip_get_data(gc);

	writel(BIT(pin), priv->regs + INEN + SET);
	return priv->input(gc, pin);
}

static int cxd90014_gpio_probe(struct platform_device *pdev)
{
	struct gpio_generic_chip_config config = { .dev = &pdev->dev, .sz = 4 };
	struct cxd90014_gpio *priv;
	int ret;

	priv = devm_kzalloc(&pdev->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(priv->regs))
		return PTR_ERR(priv->regs);

	config.dat = priv->regs + RDATA;
	config.set = priv->regs + WDATA + SET;
	config.clr = priv->regs + WDATA + CLR;
	config.dirout = priv->regs + DIR;
	ret = gpio_generic_chip_init(&priv->chip, &config);
	if (ret)
		return ret;
	priv->input = priv->chip.gc.direction_input;
	priv->chip.gc.direction_input = cxd90014_gpio_input;
	priv->chip.gc.base = -1;
	return devm_gpiochip_add_data(&pdev->dev, &priv->chip.gc, priv);
}

static const struct of_device_id cxd90014_gpio_of_match[] = {
	{ .compatible = "sony,cxd90014-gpio" },
	{ }
};
MODULE_DEVICE_TABLE(of, cxd90014_gpio_of_match);

static struct platform_driver cxd90014_gpio_driver = {
	.probe = cxd90014_gpio_probe,
	.driver = { .name = "gpio-cxd90014", .of_match_table = cxd90014_gpio_of_match },
};
module_platform_driver(cxd90014_gpio_driver);

MODULE_DESCRIPTION("Sony CXD90014 GPIO driver");
MODULE_LICENSE("GPL");
