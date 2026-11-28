/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _POWER_SUPPLY_PPS_PORT_H
#define _POWER_SUPPLY_PPS_PORT_H

#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/property.h>

/*
 * A dual-role port consumes the charger's VBUS regulator. A link back to
 * the port for PPS would create a probe cycle. Pin the bound platform
 * controller for each transaction instead. Pump operations must not wait
 * for the device lock because the controller stops the pump at teardown.
 */
static inline struct power_supply *pps_port_get(struct device *dev,
					       const char *property, bool trylock)
{
	struct fwnode_handle *fwnode;
	struct power_supply *psy = NULL;
	struct device *controller;

	fwnode = fwnode_find_reference(dev_fwnode(dev), property, 0);
	if (IS_ERR(fwnode))
		return ERR_CAST(fwnode);

	controller = bus_find_device_by_fwnode(&platform_bus_type, fwnode);
	fwnode_handle_put(fwnode);
	if (!controller)
		return NULL;

	if (!trylock)
		device_lock(controller);
	else if (!device_trylock(controller)) {
		put_device(controller);
		return ERR_PTR(-EAGAIN);
	}

	if (device_is_bound(controller))
		psy = power_supply_get_by_reference(dev_fwnode(dev), property);
	if (IS_ERR_OR_NULL(psy)) {
		device_unlock(controller);
		put_device(controller);
	}

	return psy;
}

static inline void pps_port_put(struct power_supply *psy)
{
	struct device *controller = psy->dev.parent;

	power_supply_put(psy);
	device_unlock(controller);
	put_device(controller);
}

#endif
