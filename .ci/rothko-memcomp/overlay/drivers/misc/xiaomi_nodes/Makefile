# SPDX-License-Identifier: GPL-2.0-only
# Composite target name "metis.o" ensures KBUILD_MODNAME="metis" even when
# built-in (=y), so module parameters appear under /sys/module/metis/parameters/.
obj-$(CONFIG_ROTHKO_METIS)	+= metis.o
metis-y				:= xiaomi_metis.o

obj-$(CONFIG_MI_IORAP)		+= iorap2/
obj-$(CONFIG_KSHRINK_SLABD)	+= kshrink_slabd/

ifneq ($(CONFIG_ROTHKO_MI_MEM_ENGINE)$(CONFIG_ROTHKO_TOUCH_BOOST),yy)
obj-$(CONFIG_ROTHKO_XIAOMI_PROC_NODES) += xiaomi_proc_nodes.o
endif
obj-$(CONFIG_ROTHKO_XIAOMI_PROC_NODES) += \
					   rothko_simtray.o \
					   rothko_mi_t1_gpio.o \
					   rothko_wifi_gpio.o

obj-$(CONFIG_ROTHKO_MI6) += mi6.o
obj-$(CONFIG_ROTHKO_MI_MEM_ENGINE) += unfairmem.o
obj-$(CONFIG_ROTHKO_MI_PROC_EXIT) += mi_proc_exit.o
obj-$(CONFIG_ROTHKO_MI_MEMPOOL) += mi_mempool.o
obj-$(CONFIG_ROTHKO_MI_POWERSAVE) += mi_powersave.o
