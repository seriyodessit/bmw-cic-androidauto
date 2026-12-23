/* sys/usbdi.h - QNX 6.3 USB client API (libusbdi.so.2) subset used by libcicaa.
 * Written from scratch; every layout/constant below was checked against the car's own
 * libusbdi.so.2 and its clients devc-serusb_prolific / devb-umass (see NOTES_A.md). */
#ifndef _QO_SYS_USBDI_H
#define _QO_SYS_USBDI_H
#include "../_qnx_open.h"

#define USB_VERSION   0x0110        /* [V:prolific connect parm vusb=0x110] */
#define USBD_VERSION  0x0101        /* [V:libusbdi usbd_connect accepts vusbd 0 or 0x101 (else error); prolific passes 0x101] */
#define USBD_CONNECT_WILDCARD 0xFFFFFFFFu   /* [V:prolific ident vendor/device/class = -1] */
#define USBD_CONNECT_WAIT 1         /* [V:libusbdi uses 1 when connect_wait==0; prolific passes 60] */
#define _USBDI_NFUNCS 3             /* [V:prolific funcs.nentries=3] */
#define USBD_TIME_DEFAULT 0
#define USBD_TIME_INFINITY 0xFFFFFFFFu      /* [V:prolific usbd_io(...,-1) for its endless bulk-in] */

/* URB flags (low 16 bits are kept by usbd_setup_*) */
#define URB_DIR_NONE 0x0000
#define URB_DIR_IN   0x0001         /* [V:prolific vendor read rtype 0xc0 flags 1; bulk in 5] */
#define URB_DIR_OUT  0x0002         /* [V:umass bulk out 2, CBI ADSC flags 2] */
#define URB_SHORT_XFER_OK 0x0004    /* [V:prolific/umass bulk in = 5 / 0x20005] */

/* URB status */
#define USBD_URB_STATUS_MASK 0xFF000000u    /* [V:prolific & 0xff000000] */
#define USBD_STATUS_INPROG   0x00000000u    /* [V:libusbdi status->errno map: 0 -> EBUSY] */
#define USBD_STATUS_CMP      0x01000000u    /* [V:prolific == 0x1000000] */
#define USBD_STATUS_CMP_ERR  0x02000000u    /* [V:libusbdi map] */
#define USBD_STATUS_TIMEOUT  0x04000000u    /* [V:libusbdi map -> ETIMEDOUT] */
#define USBD_STATUS_ABORTED  0x08000000u    /* [V:libusbdi map -> EINTR] */

/* USB wire values [std: USB 2.0 spec chapter 9] */
#define USB_DIRECTION_HOST 0x00
#define USB_DIRECTION_DEVICE 0x80
#define USB_TYPE_STANDARD (0 << 5)
#define USB_TYPE_CLASS    (1 << 5)
#define USB_TYPE_VENDOR   (2 << 5)
#define USB_RECIPIENT_DEVICE 0
#define USB_RECIPIENT_INTERFACE 1
#define USB_RECIPIENT_ENDPOINT 2
#define USB_DESC_DEVICE 1
#define USB_DESC_CONFIGURATION 2
#define USB_DESC_STRING 3
#define USB_DESC_INTERFACE 4        /* [V:libusbdi usbd_interface_descriptor parses type 4 under type 2] */
#define USB_DESC_ENDPOINT 5
#define USB_ENDPOINT_IN 0x80
#define USB_ENDPOINT_OUT 0x00
#define USB_ATTRIB_CONTROL 0
#define USB_ATTRIB_ISOCHRONOUS 1
#define USB_ATTRIB_BULK 2
#define USB_ATTRIB_INTERRUPT 3

struct usbd_connection;
struct usbd_device;
struct usbd_pipe;
struct usbd_urb;
struct usbd_desc_node;

typedef struct usbd_device_ident {          /* 20 bytes [V:prolific reads vendor @4 device @8 of instance] */
    _uint32 vendor;
    _uint32 device;
    _uint32 dclass;
    _uint32 subclass;
    _uint32 protocol;
} usbd_device_ident_t;

typedef struct usbd_device_instance {       /* 36 bytes [V:libusbdi usbd_attach copies 9 words; prolific path@0 devno@1] */
    _uint8 path;
    _uint8 devno;
    _uint16 generation;
    usbd_device_ident_t ident;              /* @4 */
    _uint32 config;                         /* @24 */
    _uint32 iface;                          /* @28 */
    _uint32 alternate;                      /* @32 */
} usbd_device_instance_t;

typedef struct usbd_funcs {                 /* [V:prolific: 3, insertion@4, removal@8, event@12] */
    _uint32 nentries;
    void (*insertion)(struct usbd_connection *, usbd_device_instance_t *);
    void (*removal)(struct usbd_connection *, usbd_device_instance_t *);
    void (*event)(struct usbd_connection *, usbd_device_instance_t *, _uint16);
} usbd_funcs_t;

typedef struct usbd_connect_parm {          /* 48 bytes [V:libusbdi usbd_connect reads @4,@6,@8,@20,@24,@28,@32,@34;
                                               prolific fills path@0 vusb@4 vusbd@6 argc@12 argv@16 ident@24 funcs@28 wait@32, zero @40..47] */
    const char *path;
    _uint16 vusb;
    _uint16 vusbd;
    _uint32 flags;
    int argc;
    char **argv;
    _uint32 evtbufsz;
    usbd_device_ident_t *ident;
    usbd_funcs_t *funcs;
    _uint16 connect_wait;
    _uint8 evtprio;
    _uint8 reserved[13];
} usbd_connect_parm_t;

typedef struct usbd_hcd_info {              /* 36 bytes [V:libusbdi usbd_hcd_ext_info copies 9 words]; inner fields [doc], log only */
    _uint16 vusb;
    _uint16 vusbd;
    char controller[8];
    _uint32 capabilities;
    _uint8 ndev;
    _uint8 reserved1;
    _uint16 vhcd;
    _uint32 max_td_io;
    _uint8 reserved[12];
} usbd_hcd_info_t;

/* Standard descriptors, byte-packed [std] */
typedef struct __attribute__((packed)) {
    _uint8 bLength, bDescriptorType;
} usbd_descriptor_header_t;
typedef struct __attribute__((packed)) {
    _uint8 bLength, bDescriptorType;
    _uint16 bcdUSB;
    _uint8 bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
    _uint16 idVendor, idProduct, bcdDevice;
    _uint8 iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
} usbd_device_descriptor_t;
typedef struct __attribute__((packed)) {
    _uint8 bLength, bDescriptorType;
    _uint16 wTotalLength;
    _uint8 bNumInterfaces, bConfigurationValue, iConfiguration, bmAttributes, MaxPower;
} usbd_configuration_descriptor_t;
typedef struct __attribute__((packed)) {
    _uint8 bLength, bDescriptorType;
    _uint8 bInterfaceNumber, bAlternateSetting, bNumEndpoints;   /* [V:libusbdi compares @2/@3] */
    _uint8 bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface;
} usbd_interface_descriptor_t;
typedef struct __attribute__((packed)) {
    _uint8 bLength, bDescriptorType;
    _uint8 bEndpointAddress, bmAttributes;
    _uint16 wMaxPacketSize;
    _uint8 bInterval;
} usbd_endpoint_descriptor_t;
typedef union {
    usbd_descriptor_header_t generic;
    usbd_device_descriptor_t device;
    usbd_configuration_descriptor_t configuration;
    usbd_interface_descriptor_t interface;
    usbd_endpoint_descriptor_t endpoint;
} usbd_descriptors_t;

__QBEGIN
int usbd_connect(usbd_connect_parm_t *parm, struct usbd_connection **connection);
int usbd_disconnect(struct usbd_connection *connection);
int usbd_hcd_info(struct usbd_connection *connection, usbd_hcd_info_t *info);
int usbd_attach(struct usbd_connection *connection, usbd_device_instance_t *instance, size_t extra,
                struct usbd_device **device);
int usbd_detach(struct usbd_device *device);
usbd_device_descriptor_t *usbd_device_descriptor(struct usbd_device *device, struct usbd_desc_node **node);
usbd_interface_descriptor_t *usbd_interface_descriptor(struct usbd_device *device, _uint32 cfg, _uint32 ifc,
                                                       _uint32 alt, struct usbd_desc_node **node);
usbd_descriptors_t *usbd_parse_descriptors(struct usbd_device *device, struct usbd_desc_node *root, _uint8 type,
                                           int index, struct usbd_desc_node **node);
int usbd_open_pipe(struct usbd_device *device, usbd_descriptors_t *desc, struct usbd_pipe **pipe);
int usbd_close_pipe(struct usbd_pipe *pipe);
int usbd_abort_pipe(struct usbd_pipe *pipe);
int usbd_reset_pipe(struct usbd_pipe *pipe);
/* [V:libusbdi 0x98c0: r4 = device passed unchanged to usbdi_sync_io(dev, 10, 2, 1, cmd 35, 8);
   devc-serusb_prolific calls it with its attached device (obj+44), devb-umass and
   vdev-medialaunch import it too] port reset -> the device re-enumerates */
int usbd_reset_device(struct usbd_device *device);
struct usbd_urb *usbd_alloc_urb(struct usbd_urb *link);
struct usbd_urb *usbd_free_urb(struct usbd_urb *urb);
void *usbd_alloc(size_t size);
void usbd_free(void *ptr);
/* (urb, flags, request, rtype, value, index, addr, len) [V:prolific (u,1,1,0xc0,..) = PL2303 vendor read] */
int usbd_setup_vendor(struct usbd_urb *urb, _uint32 flags, _uint16 request, _uint16 rtype, _uint16 value,
                      _uint16 index, void *addr, _uint32 len);
int usbd_setup_bulk(struct usbd_urb *urb, _uint32 flags, void *addr, _uint32 len);
int usbd_setup_interrupt(struct usbd_urb *urb, _uint32 flags, void *addr, _uint32 len);
/* [V:libusbdi usbd_io: func==NULL -> synchronous; timeout is 5th (stack) arg] */
int usbd_io(struct usbd_urb *urb, struct usbd_pipe *pipe,
            void (*func)(struct usbd_urb *, struct usbd_pipe *, void *), void *handle, _uint32 timeout);
/* [V:libusbdi: *status = urb@60, *len = urb@80, returns errno from status] */
int usbd_urb_status(struct usbd_urb *urb, _uint32 *status, _uint32 *len);
__QEND
#endif
