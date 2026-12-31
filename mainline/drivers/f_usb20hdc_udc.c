// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fujitsu F_USB20HDC high-speed USB device controller, as found in the Sony CXD90014.
 *
 * Register layout and command sequences follow Fujitsu's GPL driver in Sony's Linux 3.0.27 release:
 * Copyright (C) 2011-2012 FUJITSU SEMICONDUCTOR LIMITED
 *
 * Programmed I/O with one hardware buffer per endpoint. DMA is not used. VBUS is assumed to be present.
 */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/list.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/recorder.h>
#include <linux/slab.h>
#include <linux/unaligned.h>
#include <linux/usb/cdc.h>
#include <linux/usb/ch9.h>
#include <linux/usb/gadget.h>

#define CONF			0x000
#define  CONF_BURST_WAIT	BIT(1)
#define  CONF_SOFT_RESET	BIT(2)
#define MODE			0x004
#define  MODE_DEV_EN		BIT(1)
#define  MODE_DEV_INT_MODE	BIT(2)
#define  MODE_DEV_ADDR_LOAD	BIT(3)
#define INTEN			0x008
#define INTS			0x00c
#define  INT_DEV		BIT(1)
#define  INT_PHY_ERR		BIT(3)
#define  INT_EP(n)		BIT(16 + (n))
#define  INTS_W0C		(BIT(3) | BIT(4) | BIT(8) | BIT(9))
#define PHY_SETTING		0x018
#define EPCMD(n)		(0x040 + 4 * (n))
#define  CMD_START		BIT(0)
#define  CMD_STOP		BIT(1)
#define  CMD_INIT		BIT(2)
#define  CMD_BUFWR		BIT(3)
#define  CMD_BUFRD		BIT(4)
#define  CMD_STALL_SET		BIT(5)
#define  CMD_STALL_CLR		BIT(6)
#define  CMD_TOGGLE_CLR		BIT(8)
#define  CMD_WRITE_EN		BIT(11)
#define  CMD_IN_INTEN		BIT(12)	/* endpoint 0: IN buffer sent. Others: buffer sent or received */
#define  CMD_OUT_INTEN		BIT(13)	/* endpoint 0: OUT buffer received */
#define  CMD_IN_CLR		BIT(18)
#define  CMD_OUT_CLR		BIT(19)
#define  CMD_CLR_ALL		GENMASK(22, 18)
#define  CMD_TYPE		GENMASK(24, 23)
#define  CMD_DIR_IN		BIT(25)
#define  CMD_BUSY		BIT(31)
#define DEVC			0x200
#define  DEVC_FULL_SPEED	BIT(0)
#define  DEVC_DISCONNECT	BIT(5)
#define  DEVC_PHY_SUSPEND	BIT(16)
#define DEVS			0x204
#define  DEVS_PHY_RESET		BIT(16)
#define  DEVS_FULL_SPEED	BIT(17)
#define  DEV_SETUP		BIT(27)	/* the same bit enables in DEVC and reports in DEVS */
#define  DEV_RESET_END		BIT(28)
#define  DEV_RESET_BEGIN	BIT(29)
#define  DEVS_W0C		GENMASK(31, 24)
#define FADDR			0x208
#define  FADDR_CONFIGURED	BIT(8)
#define TSTAMP			0x20c
#define EPCTRL(n)		(0x8000 + 4 * (n))
#define  CTRL_EN		BIT(0)
#define  CTRL_OUT_EMPTY		BIT(10)
#define  CTRL_IN_INT		BIT(26)
#define  CTRL_OUT_INT		BIT(27)
#define EPCONF(n)		(0x8040 + 4 * (n))
#define  CONF_BASE		GENMASK(12, 0)	/* in words */
#define  CONF_SIZE		GENMASK(23, 13)
#define  CONF_COUNTIDX		GENMASK(28, 24)
#define EPCOUNT(i)		(0x8080 + 4 * (i))
#define  COUNT_APP		GENMASK(10, 0)
#define  COUNT_PHY		GENMASK(26, 16)
#define EPBUF			0x8100

#define NUM_EPS			12
#define EP0_SIZE		64
#define EP_SIZE			1024

enum ep0_stage { EP0_IDLE, EP0_DATA_IN, EP0_DATA_OUT, EP0_STATUS_IN, EP0_STATUS_OUT };

struct hdc_req {
	struct usb_request req;
	struct list_head node;
	bool zlp;
};

struct hdc_ep {
	struct usb_ep ep;
	struct hdc_udc *udc;
	struct list_head queue;
	char name[8];
	u8 num;
	bool in, halted, wedged, busy;
	u32 cmd;	/* configuration bits, resent with every command */
	u32 buf;	/* packet buffer offset. Endpoint 0 has a second one for OUT */
};

struct hdc_udc {
	struct usb_gadget gadget;
	struct usb_gadget_driver *driver;
	struct device *dev;
	void __iomem *regs;
	spinlock_t lock;
	struct hdc_ep eps[NUM_EPS];
	enum ep0_stage stage;
	struct hdc_req reply;	/* for requests answered here */
	__le16 reply_data;
	unsigned int asked;	/* changes of the serial line so far, see restart_asked() */
};

#define to_ep(e)	container_of(e, struct hdc_ep, ep)
#define to_req(r)	container_of(r, struct hdc_req, req)
#define to_udc(g)	container_of(g, struct hdc_udc, gadget)

static u32 rd(struct hdc_udc *udc, u32 reg) { return readl(udc->regs + reg); }
static void wr(struct hdc_udc *udc, u32 reg, u32 val) { writel(val, udc->regs + reg); }

static void command(struct hdc_ep *ep, u32 action)
{
	void __iomem *reg = ep->udc->regs + EPCMD(ep->num);
	u32 val;

	if (readl_poll_timeout_atomic(reg, val, !(val & CMD_BUSY), 0, 1000))
		dev_err_ratelimited(ep->udc->dev, "%s: controller stays busy\n", ep->name);
	writel(ep->cmd | CMD_WRITE_EN | action, reg);
	if (readl_poll_timeout_atomic(reg, val, !(val & CMD_BUSY), 0, 1000))
		dev_err_ratelimited(ep->udc->dev, "%s: command %x did not finish\n", ep->name, action);
}

static void irq_enable(struct hdc_ep *ep, u32 which, bool on)
{
	u32 cmd = on ? ep->cmd | which : ep->cmd & ~which;

	if (cmd != ep->cmd) {
		ep->cmd = cmd;
		command(ep, 0);
	}
}

static void ep_stop(struct hdc_ep *ep)
{
	struct hdc_udc *udc = ep->udc;

	if (rd(udc, EPCTRL(ep->num)) & CTRL_EN) {
		command(ep, CMD_STOP);
		udelay(rd(udc, DEVS) & DEVS_FULL_SPEED ? 2000 : 250);
	}
	ep->cmd &= ~(CMD_IN_INTEN | CMD_OUT_INTEN);
	ep->busy = false;
	command(ep, CMD_INIT);
	command(ep, CMD_STALL_CLR | CMD_TOGGLE_CLR | CMD_CLR_ALL);
}

static void ep_start(struct hdc_ep *ep, u32 type, bool in, u32 size)
{
	struct hdc_udc *udc = ep->udc;

	ep_stop(ep);
	ep->in = in;
	ep->halted = ep->wedged = false;
	ep->cmd = FIELD_PREP(CMD_TYPE, type) | (in ? CMD_DIR_IN : 0);
	wr(udc, EPCONF(ep->num), FIELD_PREP(CONF_BASE, (ep->buf & 0x7fff) / 4) | FIELD_PREP(CONF_SIZE, size) |
				 FIELD_PREP(CONF_COUNTIDX, ep->num * 2));
	command(ep, 0);
	wr(udc, INTEN, rd(udc, INTEN) | INT_EP(ep->num));
	command(ep, CMD_START);
}

static void finish(struct hdc_ep *ep, struct hdc_req *req, int status)
{
	struct hdc_udc *udc = ep->udc;

	list_del_init(&req->node);
	if (req->req.status == -EINPROGRESS)
		req->req.status = status;
	if (req == &udc->reply)
		return;
	spin_unlock(&udc->lock);
	usb_gadget_giveback_request(&ep->ep, &req->req);
	spin_lock(&udc->lock);
}

static void finish_all(struct hdc_ep *ep, int status)
{
	while (!list_empty(&ep->queue))
		finish(ep, list_first_entry(&ep->queue, struct hdc_req, node), status);
}

static struct hdc_req *current_req(struct hdc_ep *ep)
{
	return list_first_entry_or_null(&ep->queue, struct hdc_req, node);
}

static void send(struct hdc_ep *ep, const void *data, u32 len)
{
	if (len)
		memcpy_toio(ep->udc->regs + ep->buf, data, len);
	wr(ep->udc, EPCOUNT(ep->num * 2), FIELD_PREP(COUNT_APP, len));
	command(ep, CMD_BUFWR);
}

/* Send the next packet. Returns false when the request has nothing left to send. */
static bool send_next(struct hdc_ep *ep, struct hdc_req *req)
{
	u32 len = min(req->req.length - req->req.actual, ep->ep.maxpacket);

	if (!len && !req->zlp)
		return false;
	send(ep, req->req.buf + req->req.actual, len);
	req->req.actual += len;
	/* A full last packet needs an empty one after it only if asked for. */
	req->zlp = req->req.zero && len == ep->ep.maxpacket && req->req.actual == req->req.length;
	return true;
}

/* Take one received packet. Returns true when the request is complete. */
static bool receive(struct hdc_ep *ep, struct hdc_req *req)
{
	struct hdc_udc *udc = ep->udc;
	u32 idx = ep->num ? 0 : 1, len = FIELD_GET(COUNT_PHY, rd(udc, EPCOUNT(ep->num * 2 + idx)));
	u32 room = req->req.length - req->req.actual, copy = min(len, room);

	memcpy_fromio(req->req.buf + req->req.actual, udc->regs + ep->buf + idx * EP0_SIZE, copy);
	req->req.actual += copy;
	command(ep, CMD_BUFRD);
	if (len > room)
		req->req.status = -EOVERFLOW;
	return len > room || len < ep->ep.maxpacket || req->req.actual == req->req.length;
}

static void ep_run(struct hdc_ep *ep)
{
	struct hdc_req *req = current_req(ep);

	if (ep->in) {
		if (req && !ep->busy && !ep->halted) {
			ep->busy = true;
			send_next(ep, req);
			irq_enable(ep, CMD_IN_INTEN, true);
		}
		return;
	}
	while (req && !(rd(ep->udc, EPCTRL(ep->num)) & CTRL_OUT_EMPTY)) {
		if (receive(ep, req))
			finish(ep, req, 0);
		req = current_req(ep);
	}
	irq_enable(ep, CMD_IN_INTEN, req);
}

static void ep_irq(struct hdc_ep *ep)
{
	struct hdc_req *req = current_req(ep);

	if (!(rd(ep->udc, EPCTRL(ep->num)) & CTRL_IN_INT))
		return;
	command(ep, CMD_IN_CLR);
	if (ep->in) {
		if (req && send_next(ep, req))
			return;
		ep->busy = false;
		irq_enable(ep, CMD_IN_INTEN, false);
		if (req)
			finish(ep, req, 0);
	}
	ep_run(ep);
}

static void ep0_stall(struct hdc_udc *udc)
{
	udc->stage = EP0_IDLE;
	command(&udc->eps[0], CMD_STALL_SET);
}

static void ep0_status_in(struct hdc_udc *udc)
{
	udc->stage = EP0_STATUS_IN;
	send(&udc->eps[0], NULL, 0);
	irq_enable(&udc->eps[0], CMD_IN_INTEN, true);
}

static void ep0_queue(struct hdc_udc *udc, struct hdc_req *req)
{
	struct hdc_ep *ep = &udc->eps[0];

	list_add_tail(&req->node, &ep->queue);
	switch (udc->stage) {
	case EP0_DATA_IN:
		req->zlp = !req->req.length;
		send_next(ep, req);
		irq_enable(ep, CMD_IN_INTEN | CMD_OUT_INTEN, true);
		break;
	case EP0_DATA_OUT:
		irq_enable(ep, CMD_OUT_INTEN, true);
		break;
	default:
		ep0_status_in(udc);
	}
}

static void ep0_reply(struct hdc_udc *udc, u16 value, u32 len)
{
	udc->reply_data = cpu_to_le16(value);
	udc->reply.req = (struct usb_request){
		.buf = &udc->reply_data, .length = len, .status = -EINPROGRESS,
	};
	ep0_queue(udc, &udc->reply);
}

static void ep_set_halt(struct hdc_ep *ep, bool halt)
{
	ep->halted = halt;
	if (halt) {
		command(ep, CMD_STALL_SET);
	} else {
		ep->wedged = false;
		command(ep, CMD_STALL_CLR | CMD_TOGGLE_CLR);
		ep_run(ep);
	}
}

/* The requests the gadget core leaves to the controller driver. Returns false for all others. */
static bool ep0_standard(struct hdc_udc *udc, const struct usb_ctrlrequest *ctrl)
{
	u16 value = le16_to_cpu(ctrl->wValue), index = le16_to_cpu(ctrl->wIndex);
	u8 num = index & USB_ENDPOINT_NUMBER_MASK, recipient = ctrl->bRequestType & USB_RECIP_MASK;
	struct hdc_ep *ep = num && num < NUM_EPS ? &udc->eps[num] : NULL;
	bool set = ctrl->bRequest == USB_REQ_SET_FEATURE;

	if ((ctrl->bRequestType & USB_TYPE_MASK) != USB_TYPE_STANDARD)
		return false;
	switch (ctrl->bRequest) {
	case USB_REQ_SET_ADDRESS:
		wr(udc, FADDR, value & 0x7f);	/* the controller applies it after the status stage */
		usb_gadget_set_state(&udc->gadget, value ? USB_STATE_ADDRESS : USB_STATE_DEFAULT);
		ep0_reply(udc, 0, 0);
		return true;
	case USB_REQ_SET_CONFIGURATION:
		wr(udc, FADDR, (rd(udc, FADDR) & 0x7f) | (value ? FADDR_CONFIGURED : 0));
		return false;
	case USB_REQ_GET_STATUS:
		if (recipient == USB_RECIP_INTERFACE)
			return false;
		if (recipient == USB_RECIP_DEVICE)
			ep0_reply(udc, udc->gadget.is_selfpowered, 2);
		else
			ep0_reply(udc, ep && ep->halted, 2);
		return true;
	case USB_REQ_CLEAR_FEATURE:
	case USB_REQ_SET_FEATURE:
		if (recipient != USB_RECIP_ENDPOINT || value != USB_ENDPOINT_HALT)
			return false;
		if (ep && ep->ep.desc && (set || !ep->wedged))
			ep_set_halt(ep, set);
		ep0_reply(udc, 0, 0);
		return true;
	default:
		return false;
	}
}

/*
 * The camera can stop so that no thread goes on, but this driver's interrupt does. tools/usb_restart.py then sets a serial line to RTS without DTR and back to nothing, four times
 * in turn. No program does that by itself: opening a line sets both, closing it none.
 */
static bool restart_asked(struct hdc_udc *udc, const struct usb_ctrlrequest *ctrl)
{
	unsigned int lines = le16_to_cpu(ctrl->wValue);

	if (ctrl->bRequestType != (USB_DIR_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE) || ctrl->bRequest != USB_CDC_REQ_SET_CONTROL_LINE_STATE)
		return false;
	if (lines == USB_CDC_CTRL_RTS)
		udc->asked |= 1;
	else if (lines)
		udc->asked = 0;
	else if (udc->asked & 1)
		udc->asked++;
	return udc->asked == 8;
}

static void ep0_setup(struct hdc_udc *udc)
{
	struct hdc_ep *ep = &udc->eps[0];
	struct usb_ctrlrequest ctrl;
	int ret;

	command(ep, CMD_IN_CLR | CMD_OUT_CLR);
	irq_enable(ep, CMD_IN_INTEN | CMD_OUT_INTEN, false);
	finish_all(ep, -EPROTO);
	memcpy_fromio(&ctrl, udc->regs + ep->buf + EP0_SIZE, sizeof(ctrl));
	command(ep, CMD_BUFRD);

	if (!ctrl.wLength)
		udc->stage = EP0_STATUS_IN;
	else
		udc->stage = ctrl.bRequestType & USB_DIR_IN ? EP0_DATA_IN : EP0_DATA_OUT;
	if (ep0_standard(udc, &ctrl))
		return;
	if (restart_asked(udc, &ctrl)) {
		spin_unlock(&udc->lock);
		recorder_asked();
		spin_lock(&udc->lock);
	}
	if (!udc->driver)
		return ep0_stall(udc);
	spin_unlock(&udc->lock);
	ret = udc->driver->setup(&udc->gadget, &ctrl);
	spin_lock(&udc->lock);
	if (ret < 0)
		ep0_stall(udc);
}

static void ep0_irq(struct hdc_udc *udc)
{
	struct hdc_ep *ep = &udc->eps[0];
	struct hdc_req *req = current_req(ep);
	u32 pending = rd(udc, EPCTRL(0)) & (CTRL_IN_INT | CTRL_OUT_INT);

	command(ep, pending >> 26 << 18);
	if (pending & CTRL_IN_INT) {
		if (udc->stage == EP0_DATA_IN) {
			if (!req || !send_next(ep, req)) {
				udc->stage = EP0_STATUS_OUT;
				irq_enable(ep, CMD_IN_INTEN, false);
			}
		} else if (udc->stage == EP0_STATUS_IN) {
			udc->stage = EP0_IDLE;
			irq_enable(ep, CMD_IN_INTEN, false);
			if (req)
				finish(ep, req, 0);
			return;
		}
	}
	if (pending & CTRL_OUT_INT) {
		if (udc->stage == EP0_DATA_OUT && req) {
			if (receive(ep, req)) {
				irq_enable(ep, CMD_OUT_INTEN, false);
				ep0_status_in(udc);
			}
		} else if (udc->stage == EP0_STATUS_OUT || udc->stage == EP0_DATA_IN) {
			udc->stage = EP0_IDLE;
			command(ep, CMD_BUFRD);
			irq_enable(ep, CMD_IN_INTEN | CMD_OUT_INTEN, false);
			if (req)
				finish(ep, req, 0);
		}
	}
}

static void bus_reset(struct hdc_udc *udc)
{
	wr(udc, FADDR, 0);
	udc->stage = EP0_IDLE;
	for (int i = 0; i < NUM_EPS; i++) {
		if (i)
			ep_stop(&udc->eps[i]);
		finish_all(&udc->eps[i], -ESHUTDOWN);
	}
	ep_start(&udc->eps[0], USB_ENDPOINT_XFER_CONTROL, false, EP0_SIZE);
	if (udc->driver && udc->gadget.speed != USB_SPEED_UNKNOWN) {
		spin_unlock(&udc->lock);
		usb_gadget_udc_reset(&udc->gadget, udc->driver);
		spin_lock(&udc->lock);
	}
}

static irqreturn_t hdc_irq(int irq, void *data)
{
	struct hdc_udc *udc = data;
	irqreturn_t ret = IRQ_NONE;

	spin_lock(&udc->lock);
	for (int round = 0; round < 16; round++) {
		u32 devs = rd(udc, DEVS), ints = rd(udc, INTS) & rd(udc, INTEN);
		u32 dev = devs & (DEV_SETUP | DEV_RESET_BEGIN | DEV_RESET_END);

		if (!dev && !(ints & (INT_PHY_ERR | GENMASK(16 + NUM_EPS - 1, 16))))
			break;
		ret = IRQ_HANDLED;
		if (ints & INT_PHY_ERR)
			wr(udc, INTS, INTS_W0C & ~INT_PHY_ERR);
		if (dev)
			wr(udc, DEVS, DEVS_W0C & ~dev);
		if (dev & DEV_RESET_BEGIN)
			bus_reset(udc);
		if (dev & DEV_RESET_END) {
			udc->gadget.speed = rd(udc, DEVS) & DEVS_FULL_SPEED ? USB_SPEED_FULL : USB_SPEED_HIGH;
			usb_gadget_set_state(&udc->gadget, USB_STATE_DEFAULT);
			dev_info(udc->dev, "connected at %s\n", usb_speed_string(udc->gadget.speed));
		}
		if (dev & DEV_SETUP) {
			ep0_setup(udc);
			continue;
		}
		if (ints & INT_EP(0))
			ep0_irq(udc);
		for (int i = 1; i < NUM_EPS; i++)
			if (ints & INT_EP(i))
				ep_irq(&udc->eps[i]);
	}
	spin_unlock(&udc->lock);
	return ret;
}

static int hdc_ep_enable(struct usb_ep *_ep, const struct usb_endpoint_descriptor *desc)
{
	struct hdc_ep *ep = to_ep(_ep);

	guard(spinlock_irqsave)(&ep->udc->lock);
	ep->ep.maxpacket = usb_endpoint_maxp(desc);
	ep_start(ep, usb_endpoint_type(desc), usb_endpoint_dir_in(desc), ep->ep.maxpacket);
	return 0;
}

static int hdc_ep_disable(struct usb_ep *_ep)
{
	struct hdc_ep *ep = to_ep(_ep);

	guard(spinlock_irqsave)(&ep->udc->lock);
	ep_stop(ep);
	finish_all(ep, -ESHUTDOWN);
	return 0;
}

static struct usb_request *hdc_alloc_request(struct usb_ep *_ep, gfp_t gfp)
{
	struct hdc_req *req = kzalloc(sizeof(*req), gfp);

	if (!req)
		return NULL;
	INIT_LIST_HEAD(&req->node);
	return &req->req;
}

static void hdc_free_request(struct usb_ep *_ep, struct usb_request *_req)
{
	kfree(to_req(_req));
}

static int hdc_queue(struct usb_ep *_ep, struct usb_request *_req, gfp_t gfp)
{
	struct hdc_ep *ep = to_ep(_ep);
	struct hdc_req *req = to_req(_req);

	guard(spinlock_irqsave)(&ep->udc->lock);
	if (ep->num && !ep->ep.desc)
		return -ESHUTDOWN;
	_req->actual = 0;
	_req->status = -EINPROGRESS;
	req->zlp = !_req->length;
	if (!ep->num) {
		ep0_queue(ep->udc, req);
		return 0;
	}
	list_add_tail(&req->node, &ep->queue);
	ep_run(ep);
	return 0;
}

static int hdc_dequeue(struct usb_ep *_ep, struct usb_request *_req)
{
	struct hdc_ep *ep = to_ep(_ep);
	struct hdc_req *req;

	guard(spinlock_irqsave)(&ep->udc->lock);
	list_for_each_entry(req, &ep->queue, node) {
		if (&req->req == _req) {
			finish(ep, req, -ECONNRESET);
			return 0;
		}
	}
	return -EINVAL;
}

static int hdc_set_halt(struct usb_ep *_ep, int value)
{
	struct hdc_ep *ep = to_ep(_ep);

	guard(spinlock_irqsave)(&ep->udc->lock);
	if (!ep->num)
		ep0_stall(ep->udc);
	else if (value && !list_empty(&ep->queue))
		return -EAGAIN;
	else
		ep_set_halt(ep, value);
	return 0;
}

static int hdc_set_wedge(struct usb_ep *_ep)
{
	to_ep(_ep)->wedged = true;
	return hdc_set_halt(_ep, 1);
}

static const struct usb_ep_ops hdc_ep_ops = {
	.enable		= hdc_ep_enable,
	.disable	= hdc_ep_disable,
	.alloc_request	= hdc_alloc_request,
	.free_request	= hdc_free_request,
	.queue		= hdc_queue,
	.dequeue	= hdc_dequeue,
	.set_halt	= hdc_set_halt,
	.set_wedge	= hdc_set_wedge,
};

static int hdc_get_frame(struct usb_gadget *gadget)
{
	return rd(to_udc(gadget), TSTAMP) & 0x7ff;
}

static void soft_reset(struct hdc_udc *udc)
{
	u32 phy = rd(udc, PHY_SETTING), val;

	wr(udc, CONF, rd(udc, CONF) | CONF_SOFT_RESET);
	readl_poll_timeout_atomic(udc->regs + CONF, val, !(val & CONF_SOFT_RESET), 1, 10000);
	wr(udc, PHY_SETTING, phy);
}

static int hdc_pullup(struct usb_gadget *gadget, int on)
{
	struct hdc_udc *udc = to_udc(gadget);
	u32 val;

	guard(spinlock_irqsave)(&udc->lock);
	soft_reset(udc);
	if (!on)
		return 0;
	wr(udc, CONF, CONF_BURST_WAIT);
	wr(udc, INTS, 0);
	wr(udc, DEVS, 0);
	wr(udc, FADDR, 0);
	if (readl_poll_timeout_atomic(udc->regs + DEVS, val, !(val & DEVS_PHY_RESET), 1, 10000))
		dev_warn(udc->dev, "USB PHY stays in reset\n");
	wr(udc, MODE, MODE_DEV_EN | MODE_DEV_INT_MODE | MODE_DEV_ADDR_LOAD);
	ep_start(&udc->eps[0], USB_ENDPOINT_XFER_CONTROL, false, EP0_SIZE);
	wr(udc, INTEN, rd(udc, INTEN) | INT_DEV | INT_PHY_ERR);
	wr(udc, DEVC, DEV_SETUP | DEV_RESET_BEGIN | DEV_RESET_END |
		      (udc->driver->max_speed < USB_SPEED_HIGH ? DEVC_FULL_SPEED : 0));
	return 0;
}

static int hdc_start(struct usb_gadget *gadget, struct usb_gadget_driver *driver)
{
	to_udc(gadget)->driver = driver;
	return 0;
}

static int hdc_stop(struct usb_gadget *gadget)
{
	struct hdc_udc *udc = to_udc(gadget);

	guard(spinlock_irqsave)(&udc->lock);
	udc->driver = NULL;
	udc->gadget.speed = USB_SPEED_UNKNOWN;
	return 0;
}

static const struct usb_gadget_ops hdc_gadget_ops = {
	.get_frame	= hdc_get_frame,
	.pullup		= hdc_pullup,
	.udc_start	= hdc_start,
	.udc_stop	= hdc_stop,
};

static int hdc_probe(struct platform_device *pdev)
{
	struct hdc_udc *udc = devm_kzalloc(&pdev->dev, sizeof(*udc), GFP_KERNEL);
	u32 buf = EPBUF;
	int irq, ret;

	if (!udc)
		return -ENOMEM;
	udc->dev = &pdev->dev;
	udc->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(udc->regs))
		return PTR_ERR(udc->regs);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	spin_lock_init(&udc->lock);
	INIT_LIST_HEAD(&udc->reply.node);
	udc->gadget.ops = &hdc_gadget_ops;
	udc->gadget.name = "f_usb20hdc";
	udc->gadget.max_speed = USB_SPEED_HIGH;
	udc->gadget.ep0 = &udc->eps[0].ep;
	INIT_LIST_HEAD(&udc->gadget.ep_list);

	for (int i = 0; i < NUM_EPS; i++) {
		struct hdc_ep *ep = &udc->eps[i];

		snprintf(ep->name, sizeof(ep->name), "ep%d", i);
		ep->num = i;
		ep->udc = udc;
		ep->buf = buf;
		ep->ep.name = ep->name;
		ep->ep.ops = &hdc_ep_ops;
		INIT_LIST_HEAD(&ep->queue);
		INIT_LIST_HEAD(&ep->ep.ep_list);
		usb_ep_set_maxpacket_limit(&ep->ep, i ? EP_SIZE : EP0_SIZE);
		ep->ep.caps.dir_in = ep->ep.caps.dir_out = true;
		if (i) {
			ep->ep.caps.type_bulk = ep->ep.caps.type_int = true;
			list_add_tail(&ep->ep.ep_list, &udc->gadget.ep_list);
			buf += EP_SIZE;
		} else {
			ep->ep.caps.type_control = true;
			buf += 2 * EP0_SIZE;
		}
	}
	soft_reset(udc);
	ret = devm_request_irq(&pdev->dev, irq, hdc_irq, 0, dev_name(&pdev->dev), udc);
	if (ret)
		return ret;
	platform_set_drvdata(pdev, udc);
	return usb_add_gadget_udc(&pdev->dev, &udc->gadget);
}

static void hdc_remove(struct platform_device *pdev)
{
	struct hdc_udc *udc = platform_get_drvdata(pdev);

	usb_del_gadget_udc(&udc->gadget);
	soft_reset(udc);
}

static const struct of_device_id hdc_of_match[] = {
	{ .compatible = "fujitsu,f-usb20hdc" },
	{ }
};
MODULE_DEVICE_TABLE(of, hdc_of_match);

static struct platform_driver hdc_driver = {
	.probe	= hdc_probe,
	.remove	= hdc_remove,
	.driver	= { .name = "f_usb20hdc_udc", .of_match_table = hdc_of_match },
};
module_platform_driver(hdc_driver);

MODULE_DESCRIPTION("Fujitsu F_USB20HDC USB device controller driver");
MODULE_LICENSE("GPL");
