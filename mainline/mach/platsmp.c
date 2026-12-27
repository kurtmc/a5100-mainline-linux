// SPDX-License-Identifier: GPL-2.0-only
/* Starts the CXD90014's other cores. The loader leaves each one waiting for an address at its cpu-release-addr. */
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/smp.h>
#include <asm/cacheflush.h>
#include <asm/smp_plat.h>
#include <asm/smp_scu.h>

static void __init cxd90014_smp_prepare_cpus(unsigned int max_cpus)
{
	struct device_node *node = of_find_compatible_node(NULL, NULL, "arm,cortex-a5-scu");
	void __iomem *scu = of_iomap(node, 0);

	of_node_put(node);
	if (WARN_ON(!scu))
		return;
	scu_enable(scu);
	iounmap(scu);
}

static int cxd90014_boot_secondary(unsigned int cpu, struct task_struct *idle)
{
	struct device_node *node = of_get_cpu_node(cpu, NULL);
	u32 addr, *mailbox;
	int ret = of_property_read_u32(node, "cpu-release-addr", &addr);

	of_node_put(node);
	if (ret)
		return ret;
	mailbox = phys_to_virt(addr);
	WRITE_ONCE(*mailbox, __pa_symbol(secondary_startup));
	sync_cache_w(mailbox);
	dsb_sev();
	return 0;
}

static const struct smp_operations cxd90014_smp_ops __initconst = {
	.smp_prepare_cpus = cxd90014_smp_prepare_cpus,
	.smp_boot_secondary = cxd90014_boot_secondary,
};
CPU_METHOD_OF_DECLARE(cxd90014_smp, "sony,cxd90014-smp", &cxd90014_smp_ops);
