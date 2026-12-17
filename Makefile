# Out-of-tree build of the b43 driver with BCM43142 (LCN40-PHY) support.
KDIR ?= /lib/modules/$(shell uname -r)/build
KVER ?= $(shell uname -r)
FLAGS = CONFIG_B43=m CONFIG_B43_BCMA=y CONFIG_B43_PHY_LCN40=y KCFLAGS=-DCONFIG_B43_PHY_LCN40=1

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver $(FLAGS) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver clean

# Goes to updates/, which depmod prefers over the kernel's own b43.
install: all
	install -D -m 644 driver/b43.ko /lib/modules/$(KVER)/updates/b43.ko
	depmod -a $(KVER)

uninstall:
	rm -f /lib/modules/$(KVER)/updates/b43.ko
	depmod -a $(KVER)

.PHONY: all clean install uninstall
