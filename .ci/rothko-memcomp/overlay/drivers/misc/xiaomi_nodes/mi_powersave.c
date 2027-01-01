// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2024 Xiaomi Inc.
 * Power_PowerSaveModeV2, adapted from MiCode piano-w-oss
 * drivers/mihw/powersave/{powersave_main,soc_policy_control}.c.
 * One maximum QoS constraint per actual CPUFreq policy, no minimum boost.
 */
#include <linux/cpu.h>
#include <linux/cpufreq.h>
#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/pm_qos.h>
#include <linux/rothko_mi6.h>
#include <linux/sysfs.h>

#define MI_CPUS 8
#define MI_BUF 128
struct mi_policy {
	struct freq_qos_request req;
	struct cpufreq_policy *policy;
	s32 cap;
};

static DEFINE_MUTEX(mi_limit_lock);
static struct mi_policy mi_policies[MI_CPUS];
static char mi_limits[MI_BUF] = "reset";
static bool mi_boost;
static bool mi_power_on = true;

static int mi_parse_limits(char *buf, unsigned int *rates)
{
	char *token;
	unsigned int cpu = MI_CPUS, rate, i;
	bool any = false;

	for (i = 0; i < MI_CPUS; i++)
		rates[i] = 100;
	buf = strim(buf);
	if (!strcmp(buf, "reset"))
		return 0;
	while ((token = strsep(&buf, " \t\r\n")) != NULL) {
		if (!*token)
			continue;
		if (cpu == MI_CPUS) {
			if (strncmp(token, "cpu", 3) || kstrtouint(token + 3, 10, &cpu) ||
			    cpu >= MI_CPUS)
				return -EINVAL;
		} else {
			char *dot = strchr(token, '.');

			/* Accept the vendor decimal syntax, rounding down as upstream. */
			if (dot) {
				char *c = dot + 1;

				if (!*c || dot == token)
					return -EINVAL;
				for (; *c; c++)
					if (*c < '0' || *c > '9')
						return -EINVAL;
				*dot = 0;
				if (!strcmp(token, "100") && strspn(dot + 1, "0") != strlen(dot + 1))
					return -EINVAL;
			}
			if (kstrtouint(token, 10, &rate) || rate > 100)
				return -EINVAL;
			rates[cpu] = rate;
			any = true;
			cpu = MI_CPUS;
		}
	}
	return any && cpu == MI_CPUS ? 0 : -EINVAL;
}

static unsigned int mi_freq_index(unsigned int max_index, unsigned int rate)
{
	return rate >= 100 ? 0 : max_index * (100 - rate) / 100;
}

static s32 mi_cap(struct cpufreq_policy *p, unsigned int rate)
{
	struct cpufreq_frequency_table *entry;
	unsigned int i, n = 0, freq = UINT_MAX, rank;

	if (rate >= 100)
		return FREQ_QOS_MAX_DEFAULT_VALUE;
	if (!p->freq_table)
		return -ENODEV;
	cpufreq_for_each_valid_entry(entry, p->freq_table)
		n++;
	if (!n || n > 1024)
		return -EINVAL;
	rank = mi_freq_index(n - 1, rate);
	/* Preserve the MiCode descending-index mapping for either table order. */
	for (i = 0; i <= rank; i++) {
		unsigned int next = 0;

		cpufreq_for_each_valid_entry(entry, p->freq_table)
			if (entry->frequency > next && entry->frequency < freq)
				next = entry->frequency;
		if (!next)
			break;
		freq = next;
	}
	return freq > INT_MAX ? -EINVAL : (s32)freq;
}

static int mi_power_update(const char *limit, bool boost, bool on)
{
	unsigned int rates[MI_CPUS], i, cpu;
	s32 caps[MI_CPUS];
	struct cpufreq_policy *held[MI_CPUS] = {};
	char buf[MI_BUF];
	int ret;

	strscpy(buf, limit, sizeof(buf));
	ret = mi_parse_limits(buf, rates);
	if (ret)
		return ret;
	for (i = 0; i < MI_CPUS; i++)
		caps[i] = FREQ_QOS_MAX_DEFAULT_VALUE;
	for (cpu = 0; on && !boost && cpu < MI_CPUS; cpu++) {
		struct cpufreq_policy *p;
		s32 cap;

		if (rates[cpu] == 100)
			continue;
		if (cpu >= nr_cpu_ids || !cpu_possible(cpu)) {
			ret = -ENODEV;
			goto out;
		}
		p = cpufreq_cpu_get(cpu);
		if (!p) {
			ret = -ENODEV;
			goto out;
		}
		held[cpu] = p;
		i = cpumask_first(p->related_cpus);
		if (i >= MI_CPUS) {
			ret = -ERANGE;
			goto out;
		}
		cap = mi_cap(p, rates[cpu]);
		if (cap < 0) {
			ret = cap;
			goto out;
		}
		caps[i] = min(caps[i], cap);
		if (!mi_policies[i].policy) {
			ret = freq_qos_add_request(&p->constraints, &mi_policies[i].req,
						   FREQ_QOS_MAX, FREQ_QOS_MAX_DEFAULT_VALUE);
			if (ret < 0)
				goto out;
			mi_policies[i].policy = p;
			mi_policies[i].cap = FREQ_QOS_MAX_DEFAULT_VALUE;
		} else if (mi_policies[i].policy != p) {
			ret = -EAGAIN;
			goto out;
		}
	}
	for (i = 0; i < MI_CPUS; i++) {
		if (!mi_policies[i].policy)
			continue;
		ret = freq_qos_update_request(&mi_policies[i].req, caps[i]);
		if (ret < 0) {
			while (i) {
				i--;
				if (mi_policies[i].policy)
					freq_qos_update_request(&mi_policies[i].req,
								mi_policies[i].cap);
			}
			goto out;
		}
	}
	for (i = 0; i < MI_CPUS; i++)
		mi_policies[i].cap = caps[i];
	ret = 0;
out:
	for (i = 0; i < MI_CPUS; i++)
		if (held[i])
			cpufreq_cpu_put(held[i]);
	return ret;
}

static int mi_policy_notice(struct notifier_block *nb, unsigned long action, void *data)
{
	unsigned int i;

	if (action != CPUFREQ_REMOVE_POLICY)
		return NOTIFY_DONE;
	mutex_lock(&mi_limit_lock);
	for (i = 0; i < MI_CPUS; i++) {
		if (mi_policies[i].policy != data)
			continue;
		freq_qos_remove_request(&mi_policies[i].req);
		mi_policies[i].policy = NULL;
	}
	mutex_unlock(&mi_limit_lock);
	return NOTIFY_OK;
}

static struct notifier_block mi_nb = { .notifier_call = mi_policy_notice };

static ssize_t mi_power_show(struct kobject *k, struct kobj_attribute *attr, char *buf)
{
	ssize_t len;

	mutex_lock(&mi_limit_lock);
	if (!strcmp(attr->attr.name, "limit_buf"))
		len = sysfs_emit(buf, "%s\n", mi_limits);
	else
		len = sysfs_emit(buf, "%u\n",
				 !strcmp(attr->attr.name, "boost") ? mi_boost : mi_power_on);
	mutex_unlock(&mi_limit_lock);
	return len;
}

static ssize_t mi_power_store(struct kobject *k, struct kobj_attribute *attr,
			      const char *buf, size_t n)
{
	bool limit = !strcmp(attr->attr.name, "limit_buf");
	bool boost = !strcmp(attr->attr.name, "boost");
	bool b, on;
	char text[MI_BUF];
	char *arg;
	int ret = 0;

	if (!n || n >= MI_BUF || memchr(buf, 0, n))
		return -EINVAL;
	memcpy(text, buf, n);
	text[n] = 0;
	arg = strim(text);
	cpus_read_lock();
	mutex_lock(&mi_limit_lock);
	b = mi_boost;
	on = mi_power_on;
	if (!limit)
		ret = (!strcmp(arg, "0") || !strcmp(arg, "1")) ?
			kstrtobool(arg, boost ? &b : &on) : -EINVAL;
	if (!ret)
		ret = mi_power_update(limit ? arg : mi_limits, b, on);
	if (!ret) {
		if (limit)
			strscpy(mi_limits, arg, sizeof(mi_limits));
		mi_boost = b;
		mi_power_on = on;
		mi6_count(boost ? MI6_BOOST : MI6_LIMIT);
	}
	mutex_unlock(&mi_limit_lock);
	cpus_read_unlock();
	return ret ? ret : (ssize_t)n;
}

static struct kobj_attribute mi_limit_attr = __ATTR(limit_buf, 0644, mi_power_show, mi_power_store);
static struct kobj_attribute mi_boost_attr = __ATTR(boost, 0644, mi_power_show, mi_power_store);
static struct kobj_attribute mi_power_attr = __ATTR(enable, 0644, mi_power_show, mi_power_store);
static struct attribute *mi_power_attrs[] = {
	&mi_limit_attr.attr, &mi_boost_attr.attr, &mi_power_attr.attr, NULL,
};
static const struct attribute_group mi_power_group = { .attrs = mi_power_attrs };

static int __init mi_power_init(void)
{
	struct kobject *obj;
	int ret;

	ret = cpufreq_register_notifier(&mi_nb, CPUFREQ_POLICY_NOTIFIER);
	if (ret)
		return ret;
	obj = kobject_create_and_add("powersave", NULL);
	ret = obj ? sysfs_create_group(obj, &mi_power_group) : -ENOMEM;
	if (ret) {
		kobject_put(obj);
		cpufreq_unregister_notifier(&mi_nb, CPUFREQ_POLICY_NOTIFIER);
	}
	return ret;
}
late_initcall(mi_power_init);
MODULE_LICENSE("GPL");
