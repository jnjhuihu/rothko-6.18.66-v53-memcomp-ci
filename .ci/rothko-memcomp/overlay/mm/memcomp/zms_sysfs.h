/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MM_MEMCOMP_ZMS_SYSFS_H
#define _MM_MEMCOMP_ZMS_SYSFS_H

/* All stores take W, so a switch never splits a claim/submit/settle pass. */
static ssize_t zms_enabled_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", (unsigned int)READ_ONCE(mc16_zms.enabled));
}

static ssize_t zms_enabled_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	bool value;
	int ret = kstrtobool(buf, &value);

	if (ret)
		return ret;
	if (value && PAGE_SHIFT != 12)
		return -EOPNOTSUPP;
	mutex_lock(&memcomp_writeback_lock);
	WRITE_ONCE(mc16_zms.enabled, value);
	mutex_unlock(&memcomp_writeback_lock);
	return count;
}
static struct kobj_attribute zms_enabled_attr = __ATTR_RW(zms_enabled);

static ssize_t zms_quota_day_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%llu\n", (u64)READ_ONCE(mc16_zms.quota));
}

static ssize_t zms_quota_day_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	unsigned long long value;
	int ret = kstrtoull(buf, 10, &value);

	if (ret)
		return ret;
	if (value && value < PAGE_SIZE)
		return -EINVAL;
	mutex_lock(&memcomp_writeback_lock);
	WRITE_ONCE(mc16_zms.quota, value);
	mutex_unlock(&memcomp_writeback_lock);
	return count;
}
static struct kobj_attribute zms_quota_day_attr = __ATTR_RW(zms_quota_day);

static ssize_t zms_life_level_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", READ_ONCE(mc16_zms.life));
}

static ssize_t zms_life_level_store(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	unsigned int value;
	int ret = kstrtouint(buf, 10, &value);

	if (ret)
		return ret;
	if (value > 3)
		return -EINVAL;
	mutex_lock(&memcomp_writeback_lock);
	WRITE_ONCE(mc16_zms.life, value);
	mutex_unlock(&memcomp_writeback_lock);
	return count;
}
static struct kobj_attribute zms_life_level_attr = __ATTR_RW(zms_life_level);

static ssize_t zms_stat_show(struct kobject *kobj,
			     struct kobj_attribute *attr, char *buf)
{
	u64 now;
	ssize_t len;

	mutex_lock(&memcomp_writeback_lock);
	now = ktime_get_boottime_seconds();
	mc16_zms_refresh(now);
	len = sysfs_emit(buf,
		"enabled=%u blocks=%llu objects=%llu compressed=%llu shared=%llu payload_bytes=%llu\n"
		"quota_bytes=%llu life=%u limit_blocks=%llu used_blocks=%llu quota_skips=%llu\n"
		"retry_sec=%llu backoff_skips=%llu errors=%llu\n"
		"packed_reads=%lld cached=%lld read_errors=%lld\n",
		(unsigned int)mc16_zms.enabled, mc16_zms.blocks, mc16_zms.objects,
		mc16_zms.compressed, mc16_zms.packed, mc16_zms.payload,
		mc16_zms.quota, mc16_zms.life, mc16_zms_quota_blocks(),
		mc16_zms.used, mc16_zms.quota_skips,
		mc16_zms.retry_at > now ? mc16_zms.retry_at - now : 0,
		mc16_zms.backoff_skips, mc16_zms.errors,
		(long long)atomic64_read(&mc16_zms_reads),
		(long long)atomic64_read(&mc16_zms_hits),
		(long long)atomic64_read(&mc16_zms_read_errors));
	mutex_unlock(&memcomp_writeback_lock);
	return len;
}
static struct kobj_attribute zms_stat_attr = __ATTR_RO(zms_stat);
#endif
