// SPDX-License-Identifier: GPL-2.0-only
// SM-P580 rev02. Read the existing fuel-gauge state and MUIC cable detection.
#include <linux/bitfield.h>
#include <linux/extcon.h>
#include <linux/mfd/sm5703.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/power_supply.h>
#include <linux/thermal.h>
#include <linux/workqueue.h>

struct p580_sample {
	int uv, ua, capacity, temp, status, usb, ac, health, input_limit_ua;
	bool valid, voltage_valid, temp_valid;
};

struct p580_battery {
	struct i2c_client *client;
	struct extcon_dev *muic;
	struct power_supply *battery, *usb, *ac;
	struct delayed_work work;
	struct mutex lock;
	struct p580_sample sample;
	int notified_temp;
};

static int decode(int raw, int mask, int scale)
{
	int magnitude = (raw & mask) * scale / 256;

	return raw & BIT(15) ? -magnitude : magnitude;
}

/* Match the charger to the gauge by the shared battery phandle. Never
 * bind the charger child: even a read-only platform driver may switch
 * its default pinctrl state. Only the existing MFD owns the regmap.
 */
static struct i2c_client *find_pmic(struct device *dev)
{
	struct device_node *battery, *charger, *monitored, *parent;
	struct i2c_client *pmic = NULL;

	battery = of_parse_phandle(dev->of_node, "monitored-battery", 0);
	if (!battery)
		return NULL;
	for_each_compatible_node(charger, NULL, "siliconmitus,sm5703-charger") {
		if (!of_device_is_available(charger))
			continue;
		monitored = of_parse_phandle(charger, "monitored-battery", 0);
		if (monitored == battery) {
			parent = of_get_parent(charger);
			if (of_device_is_compatible(parent, "siliconmitus,sm5703"))
				pmic = of_find_i2c_device_by_node(parent);
			of_node_put(parent);
		}
		of_node_put(monitored);
		if (pmic) {
			of_node_put(charger);
			break;
		}
	}
	of_node_put(battery);
	return pmic;
}

/* Net battery current is not the charger state under display/CPU load.
 * Never read the interrupt latches or write a register. The input limit
 * is a programmed ceiling, not the current negotiated with the USB host.
 */
static int charger_state(unsigned int vbus, unsigned int chg,
			 unsigned int limit, struct p580_sample *s)
{
	unsigned int field = FIELD_GET(SM5703_VBUSCNTL_VBUSLIMIT, limit);

	if (!(vbus & SM5703_STATUS5_VBUSOK) ||
	    (vbus & (SM5703_STATUS5_VBUSOVP | SM5703_STATUS5_VBUSUVLO)))
		return POWER_SUPPLY_STATUS_NOT_CHARGING;
	if (field <= 40)
		s->input_limit_ua = 100000 + 50000 * field;
	if ((chg & SM5703_STATUS3_DONE) && s->capacity == 100)
		return POWER_SUPPLY_STATUS_FULL;
	if (chg & SM5703_STATUS3_CHGON)
		return POWER_SUPPLY_STATUS_CHARGING;
	return POWER_SUPPLY_STATUS_NOT_CHARGING;
}

static int read_charger(struct p580_battery *chip, struct p580_sample *s)
{
	struct i2c_client *pmic = find_pmic(&chip->client->dev);
	int status = POWER_SUPPLY_STATUS_UNKNOWN;
	unsigned int vbus, chg, limit;
	struct regmap *map;

	if (!pmic)
		return status;
	/* Avoid racing supplier unbind, and never wait for a PM lock. */
	if (device_trylock(&pmic->dev)) {
		map = dev_get_regmap(&pmic->dev, NULL);
		if (map && !regmap_read(map, SM5703_REG_STATUS5, &vbus) &&
		    !regmap_read(map, SM5703_REG_STATUS3, &chg) &&
		    !regmap_read(map, SM5703_REG_VBUSCNTL, &limit))
			status = charger_state(vbus, chg, limit, s);
		device_unlock(&pmic->dev);
	}
	put_device(&pmic->dev);
	return status;
}

static void refresh(struct p580_battery *chip)
{
	struct p580_sample s = {0}, old;
	struct thermal_zone_device *zone;
	int soc, voltage, current_raw, operating, temp;
	bool notify;

	operating = i2c_smbus_read_word_data(chip->client, 0x10);
	soc = i2c_smbus_read_word_data(chip->client, 0x05);
	voltage = i2c_smbus_read_word_data(chip->client, 0x07);
	current_raw = i2c_smbus_read_word_data(chip->client, 0x08);
	/* The voltage ADC may settle before the SOC estimator and current. */
	if (voltage >= 0 && voltage != 0xffff) {
		s.uv = decode(voltage, 0x7ff, 1000000);
		s.voltage_valid = s.uv >= 2500000 && s.uv <= 4500000;
	}
	if (!chip->battery)
		dev_info(&chip->client->dev, "initial valid_voltage=%d operating=%d soc_valid=%d current_valid=%d\n",
			s.voltage_valid, operating, soc >= 0 && soc != 0xffff, current_raw >= 0 && current_raw != 0xffff);
	if (operating >= 0 && (operating & 0xff) == 7 && soc >= 0 && soc != 0xffff &&
	    s.voltage_valid && current_raw >= 0 && current_raw != 0xffff) {
		int permille = decode(soc, 0x7fff, 10);

		s.ua = decode(current_raw, 0x7ff, 1000000);
		s.valid = permille >= 0 && permille <= 1000 &&
			  s.voltage_valid;
		s.capacity = min(DIV_ROUND_CLOSEST(permille * 100, 990), 100);
	}
	zone = thermal_zone_get_zone_by_name("battery-thermal");
	if (!IS_ERR(zone) && !thermal_zone_get_temp(zone, &temp)) {
		s.temp = temp / 100;
		s.temp_valid = true;
	}
	s.ac = extcon_get_state(chip->muic, EXTCON_CHG_USB_DCP) > 0;
	s.usb = !s.ac && (extcon_get_state(chip->muic, EXTCON_CHG_USB_SDP) > 0 ||
			extcon_get_state(chip->muic, EXTCON_CHG_USB_CDP) > 0 ||
			extcon_get_state(chip->muic, EXTCON_USB) > 0);
	/* P580 stock temperature thresholds, in tenths of a degree C.
	 * Report measured conditions, never raise charge current or change CV.
	 */
	mutex_lock(&chip->lock);
	old = chip->sample;
	mutex_unlock(&chip->lock);
	s.health = POWER_SUPPLY_HEALTH_UNKNOWN;
	if (s.temp_valid && s.valid) {
		if (s.uv > 4350000)
			s.health = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
		else if (s.temp >= 500 || (old.health == POWER_SUPPLY_HEALTH_OVERHEAT && s.temp > 450))
			s.health = POWER_SUPPLY_HEALTH_OVERHEAT;
		else if (s.temp <= 0 || (old.health == POWER_SUPPLY_HEALTH_COLD && s.temp < 50))
			s.health = POWER_SUPPLY_HEALTH_COLD;
		else
			s.health = POWER_SUPPLY_HEALTH_GOOD;
	}
	s.status = POWER_SUPPLY_STATUS_UNKNOWN;
	if (s.valid && (s.ac || s.usb))
		s.status = read_charger(chip, &s);
	if (s.valid && s.status == POWER_SUPPLY_STATUS_UNKNOWN) {
		if (!s.ac && !s.usb)
			s.status = POWER_SUPPLY_STATUS_DISCHARGING;
		else if (s.ua > 30000)
			s.status = POWER_SUPPLY_STATUS_CHARGING;
		else if (s.capacity == 100 && s.ua >= -30000)
			s.status = POWER_SUPPLY_STATUS_FULL;
		else
			s.status = POWER_SUPPLY_STATUS_NOT_CHARGING;
	}
	mutex_lock(&chip->lock);
	old = chip->sample;
	chip->sample = s;
	mutex_unlock(&chip->lock);

	/* Compare with the last notification, not the last sample: a slow
	 * temperature drift would otherwise never reach the one-degree delta.
	 */
	notify = old.valid != s.valid || old.voltage_valid != s.voltage_valid ||
		 old.capacity != s.capacity || old.status != s.status ||
		 old.health != s.health || old.temp_valid != s.temp_valid ||
		 abs(chip->notified_temp - s.temp) >= 10;
	if (notify)
		chip->notified_temp = s.temp;
	if (chip->battery && notify)
		power_supply_changed(chip->battery);
	if (chip->usb && (old.usb != s.usb ||
			  (s.usb && old.input_limit_ua != s.input_limit_ua)))
		power_supply_changed(chip->usb);
	if (chip->ac && (old.ac != s.ac ||
			  (s.ac && old.input_limit_ua != s.input_limit_ua)))
		power_supply_changed(chip->ac);
}

static int get_property(struct power_supply *psy, enum power_supply_property p,
			union power_supply_propval *value)
{
	struct p580_battery *chip = power_supply_get_drvdata(psy);
	struct p580_sample s;

	mutex_lock(&chip->lock);
	s = chip->sample;
	mutex_unlock(&chip->lock);

	switch (p) {
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		if (!s.input_limit_ua || !(psy->desc->type == POWER_SUPPLY_TYPE_USB ? s.usb : s.ac))
			return -ENODATA;
		value->intval = s.input_limit_ua;
		return 0;
	case POWER_SUPPLY_PROP_ONLINE:
		value->intval = psy->desc->type == POWER_SUPPLY_TYPE_USB ? s.usb : s.ac;
		return 0;
	case POWER_SUPPLY_PROP_HEALTH:
		value->intval = s.health;
		return 0;
	case POWER_SUPPLY_PROP_PRESENT:
		value->intval = s.valid;
		return 0;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		value->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		return 0;
	case POWER_SUPPLY_PROP_STATUS:
		value->intval = s.status;
		return 0;
	case POWER_SUPPLY_PROP_TEMP:
		if (!s.temp_valid)
			return -ENODATA;
		value->intval = s.temp;
		return 0;
	default:
		break;
	}
	if (p == POWER_SUPPLY_PROP_VOLTAGE_NOW && s.voltage_valid) {
		value->intval = s.uv;
		return 0;
	}
	if (!s.valid)
		return -ENODATA;
	switch (p) {
	case POWER_SUPPLY_PROP_CAPACITY: value->intval = s.capacity; break;
	case POWER_SUPPLY_PROP_CURRENT_NOW: value->intval = s.ua; break;
	default: return -EINVAL;
	}
	return 0;
}

static const enum power_supply_property battery_props[] = {
	POWER_SUPPLY_PROP_PRESENT, POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_CAPACITY, POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_CURRENT_NOW, POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_TECHNOLOGY,
};
static const enum power_supply_property charger_props[] = {
	POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

static const struct power_supply_desc battery_desc = {
	.name = "battery", .type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = battery_props, .num_properties = ARRAY_SIZE(battery_props),
	.get_property = get_property,
};
static const struct power_supply_desc usb_desc = {
	.name = "p580-usb", .type = POWER_SUPPLY_TYPE_USB,
	.properties = charger_props, .num_properties = ARRAY_SIZE(charger_props),
	.get_property = get_property,
};
static const struct power_supply_desc ac_desc = {
	.name = "p580-ac", .type = POWER_SUPPLY_TYPE_MAINS,
	.properties = charger_props, .num_properties = ARRAY_SIZE(charger_props),
	.get_property = get_property,
};

static void poll_battery(struct work_struct *work)
{
	struct p580_battery *chip = container_of(to_delayed_work(work),
					      struct p580_battery, work);

	refresh(chip);
	/* The freezable queue does not schedule wake alarms. Sample less
	 * frequently on battery, but refresh immediately after resume. */
	queue_delayed_work(system_freezable_power_efficient_wq, &chip->work,
		chip->sample.valid && !chip->sample.usb && !chip->sample.ac ? 5 * HZ : 2 * HZ);
}

static int p580_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct power_supply_config config = {0};
	struct p580_battery *chip;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_SMBUS_READ_WORD_DATA))
		return -EOPNOTSUPP;
	chip = devm_kzalloc(dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;
	chip->client = client;
	chip->muic = extcon_get_edev_by_phandle(dev, 0);
	if (IS_ERR(chip->muic))
		return dev_err_probe(dev, PTR_ERR(chip->muic), "MUIC unavailable\n");
	mutex_init(&chip->lock);
	i2c_set_clientdata(client, chip);
	config.drv_data = chip;
	refresh(chip);
	chip->battery = devm_power_supply_register(dev, &battery_desc, &config);
	if (IS_ERR(chip->battery))
		return PTR_ERR(chip->battery);
	chip->usb = devm_power_supply_register(dev, &usb_desc, &config);
	if (IS_ERR(chip->usb))
		return PTR_ERR(chip->usb);
	chip->ac = devm_power_supply_register(dev, &ac_desc, &config);
	if (IS_ERR(chip->ac))
		return PTR_ERR(chip->ac);
	INIT_DELAYED_WORK(&chip->work, poll_battery);
	queue_delayed_work(system_freezable_power_efficient_wq, &chip->work,
			   chip->sample.voltage_valid ? 2 * HZ : HZ / 2);
	return 0;
}

static void p580_remove(struct i2c_client *client)
{
	struct p580_battery *chip = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&chip->work);
}

static const struct of_device_id p580_match[] = {
	{ .compatible = "samsung,gtanotexlwifi-battery-monitor" }, { },
};
MODULE_DEVICE_TABLE(of, p580_match);

static int p580_resume(struct device *dev)
{
	struct p580_battery *chip = dev_get_drvdata(dev);

	mod_delayed_work(system_freezable_power_efficient_wq, &chip->work, 0);
	return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(p580_pm, NULL, p580_resume);

static struct i2c_driver p580_driver = {
	.driver = { .name = "p580-battery", .of_match_table = p580_match, .pm = pm_sleep_ptr(&p580_pm) },
	.probe = p580_probe, .remove = p580_remove,
};
module_i2c_driver(p580_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read-only SM-P580 battery monitor");
