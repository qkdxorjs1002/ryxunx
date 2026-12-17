// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/power_supply.h>
#include <linux/suspend.h>
#include "fki_power.h"

static DEFINE_MUTEX(pm_lock);
static const struct fki_sleep_ops *ops;
static bool suspended;
static unsigned int resumes;

static int prop(struct power_supply *psy, enum power_supply_property p)
{
	union power_supply_propval v;

	return power_supply_get_property(psy, p, &v) ? -1 : v.intval;
}

static int magnitude(struct power_supply *psy, enum power_supply_property key)
{
	union power_supply_propval v;

	if (power_supply_get_property(psy, key, &v) || v.intval == INT_MIN)
		return -1;
	return abs(v.intval);
}

static int read_pack(struct power_supply *psy, void *data)
{
	struct fki_power *s = data;
	int status, capacity;

	if (psy->desc->type != POWER_SUPPLY_TYPE_BATTERY ||
	    prop(psy, POWER_SUPPLY_PROP_SCOPE) == POWER_SUPPLY_SCOPE_DEVICE)
		return 0;
	s->present = prop(psy, POWER_SUPPLY_PROP_PRESENT);
	if (s->present == 0)
		return 0;
	capacity = prop(psy, POWER_SUPPLY_PROP_CAPACITY);
	s->percent = capacity >= 0 && capacity <= 100 ? capacity : -1;
	/* Some fixed embedded packs expose valid charge but no presence
	 * property. A missing pack has already been rejected above. */
	if (s->present < 0 && s->percent >= 0)
		s->present = 1;
	status = prop(psy, POWER_SUPPLY_PROP_STATUS);
	if (status > POWER_SUPPLY_STATUS_UNKNOWN)
		s->charging = status == POWER_SUPPLY_STATUS_CHARGING;
	s->voltage_uv = prop(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW);
	s->design_uv = prop(psy, POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN);
	s->charge_uah = prop(psy, POWER_SUPPLY_PROP_CHARGE_NOW);
	s->full_uah = prop(psy, POWER_SUPPLY_PROP_CHARGE_FULL);
	s->energy_uwh = prop(psy, POWER_SUPPLY_PROP_ENERGY_NOW);
	s->full_uwh = prop(psy, POWER_SUPPLY_PROP_ENERGY_FULL);
	s->cycles = prop(psy, POWER_SUPPLY_PROP_CYCLE_COUNT);
	s->current_ua = magnitude(psy, POWER_SUPPLY_PROP_CURRENT_NOW);
	s->power_uw = magnitude(psy, POWER_SUPPLY_PROP_POWER_NOW);
	if (status == POWER_SUPPLY_STATUS_CHARGING) {
		s->direction = 1;
		s->remaining_sec = prop(psy, POWER_SUPPLY_PROP_TIME_TO_FULL_NOW);
	} else if (status == POWER_SUPPLY_STATUS_DISCHARGING) {
		s->direction = -1;
		s->remaining_sec = prop(psy, POWER_SUPPLY_PROP_TIME_TO_EMPTY_NOW);
	}
	return 1;
}

int fki_power_read(struct fki_power *s)
{
	int online;

	if (!s)
		return -EINVAL;
	online = power_supply_is_system_supplied();
	*s = (struct fki_power){ .online = online < 0 ? -1 : !!online,
		.present = -1, .percent = -1, .charging = -1, .voltage_uv = -1,
		.design_uv = -1, .charge_uah = -1, .full_uah = -1,
		.energy_uwh = -1, .full_uwh = -1, .current_ua = -1,
		.power_uw = -1, .remaining_sec = -1, .cycles = -1,
		.resume_count = READ_ONCE(resumes) };
	return power_supply_for_each_psy(s, read_pack) < 0 ? -EIO : 0;
}
EXPORT_SYMBOL(fki_power_read);

int fki_power_bind(const struct fki_sleep_ops *client)
{
	int r = 0;

	if (!client || !client->prepare || !client->resume)
		return -EINVAL;
	mutex_lock(&pm_lock);
	if (ops || suspended)
		r = -EBUSY;
	else
		ops = client;
	mutex_unlock(&pm_lock);
	return r;
}
EXPORT_SYMBOL(fki_power_bind);

void fki_power_unbind(const struct fki_sleep_ops *client)
{
	mutex_lock(&pm_lock);
	if (ops == client)
		ops = NULL;
	mutex_unlock(&pm_lock);
}
EXPORT_SYMBOL(fki_power_unbind);

/* A refusal aborts sleep. The PM core can also undo a successful prepare
 * if a later notifier objects. Restore the client in either POST case. */
static int power_event(struct notifier_block *nb, unsigned long event, void *arg)
{
	int err = 0;

	mutex_lock(&pm_lock);
	switch (event) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
		if (ops)
			err = ops->prepare();
		suspended = !err;
		break;
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
		if (suspended) {
			WRITE_ONCE(resumes, resumes + 1);
			if (ops)
				ops->resume();
			suspended = false;
		}
		break;
	}
	mutex_unlock(&pm_lock);
	return notifier_from_errno(err);
}

static struct notifier_block power_nb = { .notifier_call = power_event };

int rx_pm_start(void) { return register_pm_notifier(&power_nb); }
void rx_pm_stop(void) { unregister_pm_notifier(&power_nb); }
