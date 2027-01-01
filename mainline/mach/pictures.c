// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/pictures: the memory into which the CXD90014's picture units write, for programs that read it, through the
 * processor's caches. /dev/mem gives it without, and then every read goes to the memory chips.
 *
 * mmap() takes the physical address as the offset, for reading only. The units write behind the caches' back, so
 * PICTURES_FRESH has to follow every new picture before it is read.
 */
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/uaccess.h>
#include <asm/cacheflush.h>
#include <asm/outercache.h>

struct pictures_range {
	__u32 address, size;
};
#define PICTURES_FRESH	_IOW('P', 0x51, struct pictures_range)

#define WINDOWS		3
#define LINE		32

struct pictures {
	struct miscdevice misc;
	struct resource *window[WINDOWS];
	void *seen[WINDOWS];
};

static int find_window(const struct pictures *p, u64 address, u64 size)
{
	for (int i = 0; i < WINDOWS; i++)
		if (size && address >= p->window[i]->start && address + size <= (u64)p->window[i]->end + 1)
			return i;
	return -1;
}

static int pictures_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct pictures *p = container_of(file->private_data, struct pictures, misc);
	unsigned long size = vma->vm_end - vma->vm_start;

	if (find_window(p, (u64)vma->vm_pgoff << PAGE_SHIFT, size) < 0)
		return -EINVAL;
	if (vma->vm_flags & VM_WRITE)
		return -EPERM;
	vm_flags_clear(vma, VM_MAYWRITE);
	return remap_pfn_range(vma, vma->vm_start, vma->vm_pgoff, size, vma->vm_page_prot);
}

static long pictures_ioctl(struct file *file, unsigned int command, unsigned long argument)
{
	struct pictures *p = container_of(file->private_data, struct pictures, misc);
	struct pictures_range r;
	void *at;
	int i;

	if (command != PICTURES_FRESH)
		return -ENOTTY;
	if (copy_from_user(&r, (void __user *)argument, sizeof(r)))
		return -EFAULT;
	i = find_window(p, r.address, r.size);
	if (i < 0 || !IS_ALIGNED(r.address | r.size, LINE))
		return -EINVAL;

	/* Nobody writes through these mappings, so no line has anything to write back. The outer cache goes first, or the inner one could fill from it again. */
	at = p->seen[i] + (r.address - p->window[i]->start);
	outer_inv_range(r.address, r.address + r.size);
	dmac_flush_range(at, at + r.size);
	return 0;
}

static const struct file_operations pictures_fops = {
	.owner = THIS_MODULE,
	.mmap = pictures_mmap,
	.unlocked_ioctl = pictures_ioctl,
};

static int pictures_probe(struct platform_device *pdev)
{
	struct pictures *p = devm_kzalloc(&pdev->dev, sizeof(*p), GFP_KERNEL);

	if (!p)
		return -ENOMEM;
	for (int i = 0; i < WINDOWS; i++) {
		p->window[i] = platform_get_resource(pdev, IORESOURCE_MEM, i);
		if (!p->window[i])
			return -EINVAL;
		p->seen[i] = devm_memremap(&pdev->dev, p->window[i]->start, resource_size(p->window[i]), MEMREMAP_WB);
		if (IS_ERR(p->seen[i]))
			return PTR_ERR(p->seen[i]);
	}
	p->misc = (struct miscdevice){ .minor = MISC_DYNAMIC_MINOR, .name = "pictures", .fops = &pictures_fops, .parent = &pdev->dev, .mode = 0400 };
	return misc_register(&p->misc);
}

static const struct of_device_id pictures_ids[] = { { .compatible = "sony,cxd90014-pictures" }, { } };

static struct platform_driver pictures_driver = {
	.probe = pictures_probe,
	.driver = { .name = "cxd90014-pictures", .of_match_table = pictures_ids, .suppress_bind_attrs = true },
};
builtin_platform_driver(pictures_driver);
