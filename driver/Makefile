ARCH ?= arm64
CROSS_COMPILE ?= aarch64-linux-gnu-
KDIR ?= ../third_party/linux
PWD := $(shell pwd)

obj-m += edge_hw_drv.o

all:
	$(MAKE) -C $(KDIR) M=$(PWD) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) clean
