// SPDX-License-Identifier: GPL-2.0
/* Clock gates of the Sony CXD90014. Each register has a data word at +0, a set word at +4 and a clear word at +8. */
#include <linux/bits.h>
#include <linux/clk-provider.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>

#define CLKRST_SET	4
#define CLKRST_CLR	8

struct cxd90014_gate {
	struct clk_hw hw;
	void __iomem *reg;
	u32 mask;
};

/* Index is the clock number in the device tree. */
static const struct {
	const char *name;
	u16 reg;
	u32 mask;
} cxd90014_gates[] = {
	{ "sdif0", 0x70, 0x00000f },
	{ "sdif1", 0x70, 0x000f00 },
	{ "sdif2", 0x70, 0x0f0000 },
	/* Serial port 1, to the screen. Sony sets both before using it; which is clock and which is reset is not known. */
	{ "sio1", 0x30, BIT(25) },
	{ "sio1_on", 0xb0, BIT(12) },
};

#define to_gate(h) container_of(h, struct cxd90014_gate, hw)

static int cxd90014_gate_enable(struct clk_hw *hw)
{
	writel(to_gate(hw)->mask, to_gate(hw)->reg + CLKRST_SET);
	return 0;
}

static void cxd90014_gate_disable(struct clk_hw *hw)
{
	writel(to_gate(hw)->mask, to_gate(hw)->reg + CLKRST_CLR);
}

static int cxd90014_gate_is_enabled(struct clk_hw *hw)
{
	return (readl(to_gate(hw)->reg) & to_gate(hw)->mask) == to_gate(hw)->mask;
}

static const struct clk_ops cxd90014_gate_ops = {
	.enable = cxd90014_gate_enable,
	.disable = cxd90014_gate_disable,
	.is_enabled = cxd90014_gate_is_enabled,
};

static int cxd90014_clk_probe(struct platform_device *pdev)
{
	const struct clk_parent_data parent = { .index = 0 };
	struct device *dev = &pdev->dev;
	struct clk_hw_onecell_data *data;
	struct cxd90014_gate *gate;
	void __iomem *base;
	int i, ret;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);
	data = devm_kzalloc(dev, struct_size(data, hws, ARRAY_SIZE(cxd90014_gates)), GFP_KERNEL);
	gate = devm_kcalloc(dev, ARRAY_SIZE(cxd90014_gates), sizeof(*gate), GFP_KERNEL);
	if (!data || !gate)
		return -ENOMEM;
	data->num = ARRAY_SIZE(cxd90014_gates);
	for (i = 0; i < data->num; i++) {
		const struct clk_init_data init = {
			.name = cxd90014_gates[i].name,
			.ops = &cxd90014_gate_ops,
			.parent_data = &parent,
			.num_parents = 1,
		};

		gate[i].reg = base + cxd90014_gates[i].reg;
		gate[i].mask = cxd90014_gates[i].mask;
		gate[i].hw.init = &init;
		ret = devm_clk_hw_register(dev, &gate[i].hw);
		if (ret)
			return ret;
		data->hws[i] = &gate[i].hw;
	}
	return devm_of_clk_add_hw_provider(dev, of_clk_hw_onecell_get, data);
}

static const struct of_device_id cxd90014_clk_of_match[] = {
	{ .compatible = "sony,cxd90014-clkrst" },
	{ }
};

static struct platform_driver cxd90014_clk_driver = {
	.probe = cxd90014_clk_probe,
	.driver = {
		.name = "clk-cxd90014",
		.of_match_table = cxd90014_clk_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(cxd90014_clk_driver);
