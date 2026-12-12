KDIR ?= $(HOME)/kernel/linux

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules
	python3 $(KDIR)/scripts/clang-tools/gen_compile_commands.py -d $(CURDIR) -o $(CURDIR)/../compile_commands.json

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
	rm -f $(CURDIR)/../compile_commands.json
