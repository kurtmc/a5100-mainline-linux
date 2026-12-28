// SPDX-License-Identifier: GPL-2.0
/*
 * Clocks of the Sony CXD90014. Each gate register has a data word at +0, a set word at +4 and a clear word at +8.
 * The SD controllers also have a divider each. Its three values and the order of the writes are the ones Sony's card driver uses.
 */
#include <linux/bits.h>
#include <linux/clk-provider.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>

#define CLKRST_SET	4
#define CLKRST_CLR	8
#define CLKRST_SOURCE	0x10	/* a bit for each SD controller: 0 = the 768 MHz PLL, 1 = another one */
#define DIV_APPLY	0x30	/* write 1, reads 0 again when the new values are in use */
#define DIV_VALUE(n)	(n)		/* divider - 1 */
#define DIV_QUARTER(n)	(0x10 + (n))	/* a quarter of the divider - 1 */
#define DIV_MASK(n)	(0x20 + (n))
#define DIV_MAX		32

struct cxd90014_gate {
	struct clk_hw hw;
	void __iomem *base;
	void __iomem *div;
	void __iomem *reg;
	u32 mask;
	u32 source;
	u16 divider;
};

/* Index is the clock number in the device tree. */
static const struct {
	const char *name;
	u16 reg;
	u32 mask;
	u32 source;
	u16 divider;
} cxd90014_gates[] = {
	{ "sdif0", 0x70, 0x00000f, BIT(0), 0x130 },
	{ "sdif1", 0x70, 0x000f00, BIT(1), 0x100 },
	{ "sdif2", 0x70, 0x0f0000, BIT(2), 0x160 },
	/* Serial port 1, to the screen. Sony sets both before using it; which is clock and which is reset is not known. */
	{ "sio1", 0x30, BIT(25) },
	{ "sio1_on", 0xb0, BIT(12) },
	/* I2C controller 1, to the touch panel. The same is unknown for these three. */
	{ "i2c1", 0x40, BIT(1) },
	{ "i2c1_bus", 0x60, BIT(17) },
	{ "i2c1_on", 0xb0, BIT(3) },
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

static unsigned long cxd90014_sdif_recalc_rate(struct clk_hw *hw, unsigned long parent_rate)
{
	struct cxd90014_gate *gate = to_gate(hw);

	if (readl(gate->base + CLKRST_SOURCE) & gate->source)
		return 0;	/* not from this parent */
	return parent_rate / ((readl(gate->div + DIV_VALUE(gate->divider)) & (DIV_MAX - 1)) + 1);
}

static int cxd90014_sdif_determine_rate(struct clk_hw *hw, struct clk_rate_request *req)
{
	unsigned long div = DIV_ROUND_UP(req->best_parent_rate, max(req->rate, 1UL));

	req->rate = req->best_parent_rate / clamp(round_up(div, 4), 4UL, (unsigned long)DIV_MAX);
	return 0;
}

static int cxd90014_sdif_set_rate(struct clk_hw *hw, unsigned long rate, unsigned long parent_rate)
{
	struct cxd90014_gate *gate = to_gate(hw);
	u32 div = DIV_ROUND_CLOSEST(parent_rate, rate), val;
	int on = cxd90014_gate_is_enabled(hw), ret;

	cxd90014_gate_disable(hw);
	writel(readl(gate->base + CLKRST_SOURCE) & ~gate->source, gate->base + CLKRST_SOURCE);
	writel(div - 1, gate->div + DIV_VALUE(gate->divider));
	writel(div / 4 - 1, gate->div + DIV_QUARTER(gate->divider));
	writel(0x3f, gate->div + DIV_MASK(gate->divider));
	writel(1, gate->div + DIV_APPLY);
	ret = readl_poll_timeout_atomic(gate->div + DIV_APPLY, val, !(val & 1), 1, 1000);
	if (on)
		cxd90014_gate_enable(hw);
	return ret;
}

static const struct clk_ops cxd90014_sdif_ops = {
	.enable = cxd90014_gate_enable,
	.disable = cxd90014_gate_disable,
	.is_enabled = cxd90014_gate_is_enabled,
	.recalc_rate = cxd90014_sdif_recalc_rate,
	.determine_rate = cxd90014_sdif_determine_rate,
	.set_rate = cxd90014_sdif_set_rate,
};

static int cxd90014_clk_probe(struct platform_device *pdev)
{
	const struct clk_parent_data parent = { .index = 0 };
	struct device *dev = &pdev->dev;
	struct clk_hw_onecell_data *data;
	struct cxd90014_gate *gate;
	void __iomem *base, *div;
	int i, ret;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);
	div = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(div))
		return PTR_ERR(div);
	data = devm_kzalloc(dev, struct_size(data, hws, ARRAY_SIZE(cxd90014_gates)), GFP_KERNEL);
	gate = devm_kcalloc(dev, ARRAY_SIZE(cxd90014_gates), sizeof(*gate), GFP_KERNEL);
	if (!data || !gate)
		return -ENOMEM;
	data->num = ARRAY_SIZE(cxd90014_gates);
	for (i = 0; i < data->num; i++) {
		const struct clk_init_data init = {
			.name = cxd90014_gates[i].name,
			.ops = cxd90014_gates[i].divider ? &cxd90014_sdif_ops : &cxd90014_gate_ops,
			.parent_data = &parent,
			.num_parents = cxd90014_gates[i].divider ? 1 : 0,
		};

		gate[i].base = base;
		gate[i].div = div;
		gate[i].source = cxd90014_gates[i].source;
		gate[i].divider = cxd90014_gates[i].divider;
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
