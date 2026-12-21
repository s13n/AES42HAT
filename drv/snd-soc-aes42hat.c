// SPDX-License-Identifier: GPL-2.0-only
/*
 * ASoC codec driver for the AES42HAT: 8 channels of AES3/AES42 in and out.
 *
 * The HAT's control processor (I2C 0x74, "board control") configures the
 * four SRC4392 transceivers; the clock synthesizer CS2000 (I2C 0x4f)
 * produces MCLK, from which the HAT derives the I2S bit and word clocks.
 * The HAT is clock provider on the I2S bus, the host is consumer.
 *
 * This first version runs from the internal reference only: hw_params
 * sets MCLK to 512, 256 or 128 times the sampling rate (single, double,
 * quad rate), tells the control processor the rate factor and the MCLK
 * frequency (board control 0x02, 0x14..0x17, firmware version 5), and
 * programs the CS2000 as a frequency synthesizer from its 10 MHz
 * reference. Sampling rates are limited to 32..216 kHz (SRC4392).
 *
 * The optional reset-gpios property names the control processor's reset
 * (GPIO12 on the Pi, active low); the driver releases it at probe and waits
 * for the firmware. While the driver holds it, ISP flashing through the UART
 * needs the driver unbound first; SWD flashing is unaffected.
 *
 * Register descriptions: fw/Readme.md of the AES42HAT repository
 * ("Address 0x74 (Board control)"), CS2000-CP data sheet DS761.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

/* Board control registers (I2C 0x74) */
#define CTL_VERSION		0x01
#define CTL_RATE		0x02	/* bits 1..0 rate factor, bit 6 rejected, bit 7 WCLK running */
#define CTL_RATE_REJECTED	0x40
#define CTL_MCLK		0x14	/* 4 bytes, Hz, little endian */
#define CTL_MIN_VERSION		5

/* CS2000 registers (I2C 0x4f) */
#define CS2000_ADDR		0x4f
#define CS2000_INCR		0x80	/* auto increment of the map address */
#define CS2000_DEVCTRL		0x02	/* bit 7 Unlock */
#define CS2000_DEVCFG1		0x03
#define CS2000_DEVCFG2		0x04
#define CS2000_GLOBAL		0x05	/* bit 3 Freeze, bit 0 EnDevCfg2 */
#define CS2000_RATIO0		0x06	/* 4 bytes, big endian */
#define CS2000_FUNC1		0x16
#define CS2000_FUNC2		0x17
#define CS2000_UNLOCK		0x80

#define AES42HAT_REF_HZ		10000000	/* CS2000 timing reference (crystal or 10 MHz input) */
#define AES42HAT_RATE_MIN	32000
#define AES42HAT_RATE_MAX	216000		/* SRC4392: MCLK at most 27.7 MHz, 128 fs */

struct aes42hat {
	struct i2c_client *ctl;		/* control processor, board control */
	struct i2c_client *cs2000;	/* clock synthesizer */
	struct gpio_desc *reset;	/* control processor reset, optional */
	struct mutex lock;		/* serializes clock changes */
	unsigned int mclk;		/* MCLK in effect, Hz, 0 = unknown */
	u8 factor;			/* rate factor in effect: 1 single, 2 double, 3 quad */
};

static int cs2000_write(struct aes42hat *hat, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(hat->cs2000, reg, val);
}

/*
 * Frequency synthesizer from the timing reference: MCLK = ratio * ref,
 * ratio in 12.20 format, R-Mod 1. The register values besides the ratio are
 * the ones the bench script CS2000.sh used: AuxOutSrc = reference (ACLK for
 * the control processor), ClkOutUnl = 1 (MCLK keeps running while the PLL
 * locks), AuxLockCfg = 1. A change of the ratio makes the CS2000 lose lock
 * and acquire it again (data sheet 5.6.2): fine at a rate change.
 */
static int cs2000_set_mclk(struct aes42hat *hat, unsigned int mclk)
{
	u32 ratio = (u32)div_u64(((u64)mclk << 20) + AES42HAT_REF_HZ / 2, AES42HAT_REF_HZ);
	u8 buf[4] = { ratio >> 24, ratio >> 16, ratio >> 8, ratio };
	int ret, i;

	ret = cs2000_write(hat, CS2000_GLOBAL, 0x09);			/* Freeze, EnDevCfg2 */
	if (!ret)
		ret = i2c_smbus_write_i2c_block_data(hat->cs2000, CS2000_RATIO0 | CS2000_INCR,
						     sizeof(buf), buf);
	if (!ret)
		ret = cs2000_write(hat, CS2000_DEVCFG1, 0x01);		/* R-Mod 1, Ratio 0, EnDevCfg1 */
	if (!ret)
		ret = cs2000_write(hat, CS2000_DEVCFG2, 0x00);		/* static ratio, no CLK_IN */
	if (!ret)
		ret = cs2000_write(hat, CS2000_FUNC1, 0x10);
	if (!ret)
		ret = cs2000_write(hat, CS2000_FUNC2, 0x10);
	if (!ret)
		ret = cs2000_write(hat, CS2000_GLOBAL, 0x01);		/* unfreeze */
	if (ret)
		return ret;

	/* PLL lock time from the reference: 1..3 ms (data sheet); Unlock is sticky */
	for (i = 0; i < 50; i++) {
		usleep_range(2000, 3000);
		ret = i2c_smbus_read_byte_data(hat->cs2000, CS2000_DEVCTRL);
		if (ret < 0)
			return ret;
		if (!(ret & CS2000_UNLOCK)) {
			ret = i2c_smbus_read_byte_data(hat->cs2000, CS2000_DEVCTRL);
			if (ret < 0)
				return ret;
			if (!(ret & CS2000_UNLOCK))
				return 0;
		}
	}
	return -ETIMEDOUT;
}

/* Tell the control processor the MCLK frequency and the rate factor. */
static int ctl_set_clock(struct aes42hat *hat, u8 factor, unsigned int mclk)
{
	u8 buf[4] = { mclk, mclk >> 8, mclk >> 16, mclk >> 24 };
	int ret;

	ret = i2c_smbus_write_i2c_block_data(hat->ctl, CTL_MCLK, sizeof(buf), buf);
	if (!ret)
		ret = i2c_smbus_write_byte_data(hat->ctl, CTL_RATE, factor);	/* MCLK takes effect with it */
	if (ret)
		return ret;
	ret = i2c_smbus_read_byte_data(hat->ctl, CTL_RATE);
	if (ret < 0)
		return ret;
	return (ret & CTL_RATE_REJECTED) ? -EINVAL : 0;
}

static int aes42hat_set_rate(struct aes42hat *hat, unsigned int rate)
{
	unsigned int mult = rate <= 54000 ? 512 : rate <= 108000 ? 256 : 128;
	u8 factor = mult == 512 ? 1 : mult == 256 ? 2 : 3;
	unsigned int mclk = rate * mult;
	struct device *dev = &hat->ctl->dev;
	int ret;

	if (rate < AES42HAT_RATE_MIN || rate > AES42HAT_RATE_MAX)
		return -EINVAL;

	mutex_lock(&hat->lock);
	if (mclk == hat->mclk && factor == hat->factor) {
		mutex_unlock(&hat->lock);
		return 0;
	}
	ret = ctl_set_clock(hat, factor, mclk);
	if (ret) {
		dev_err(dev, "control processor refused %u Hz (MCLK %u Hz): %d\n", rate, mclk, ret);
		goto out;
	}
	ret = cs2000_set_mclk(hat, mclk);
	if (ret) {
		dev_err(dev, "clock synthesizer: MCLK %u Hz failed: %d\n", mclk, ret);
		hat->mclk = 0;
		goto out;
	}
	hat->mclk = mclk;
	hat->factor = factor;
	dev_dbg(dev, "%u Hz: MCLK %u Hz, rate factor %u\n", rate, mclk, factor);
out:
	mutex_unlock(&hat->lock);
	return ret;
}

static int aes42hat_hw_params(struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params,
			      struct snd_soc_dai *dai)
{
	struct aes42hat *hat = snd_soc_component_get_drvdata(dai->component);

	return aes42hat_set_rate(hat, params_rate(params));
}

static int aes42hat_set_fmt(struct snd_soc_dai *dai, unsigned int fmt)
{
	/* The HAT drives the bit and word clocks, I2S format, normal polarity. */
	if ((fmt & SND_SOC_DAIFMT_CLOCK_PROVIDER_MASK) != SND_SOC_DAIFMT_CBP_CFP)
		return -EINVAL;
	if ((fmt & SND_SOC_DAIFMT_FORMAT_MASK) != SND_SOC_DAIFMT_I2S)
		return -EINVAL;
	if ((fmt & SND_SOC_DAIFMT_INV_MASK) != SND_SOC_DAIFMT_NB_NF)
		return -EINVAL;
	return 0;
}

static const struct snd_soc_dai_ops aes42hat_dai_ops = {
	.hw_params = aes42hat_hw_params,
	.set_fmt = aes42hat_set_fmt,
};

#define AES42HAT_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE | SNDRV_PCM_FMTBIT_S32_LE)

static struct snd_soc_dai_driver aes42hat_dai = {
	.name = "aes42hat-hifi",
	.playback = {
		.stream_name = "Playback",
		.channels_min = 2,
		.channels_max = 8,
		.rates = SNDRV_PCM_RATE_CONTINUOUS,
		.rate_min = AES42HAT_RATE_MIN,
		.rate_max = AES42HAT_RATE_MAX,
		.formats = AES42HAT_FORMATS,
	},
	.capture = {
		.stream_name = "Capture",
		.channels_min = 2,
		.channels_max = 8,
		.rates = SNDRV_PCM_RATE_CONTINUOUS,
		.rate_min = AES42HAT_RATE_MIN,
		.rate_max = AES42HAT_RATE_MAX,
		.formats = AES42HAT_FORMATS,
	},
	.ops = &aes42hat_dai_ops,
	.symmetric_rate = 1,		/* one clock for both directions */
};

static const struct snd_soc_component_driver aes42hat_component = {
	.name = "aes42hat",
	.endianness = 1,
};

static int aes42hat_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct aes42hat *hat;
	int ret, i;

	hat = devm_kzalloc(dev, sizeof(*hat), GFP_KERNEL);
	if (!hat)
		return -ENOMEM;
	hat->ctl = client;
	mutex_init(&hat->lock);
	i2c_set_clientdata(client, hat);

	/* Release the control processor from reset (deasserted = high), then
	 * give its firmware time to start: it answers I2C within a few ms. */
	hat->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(hat->reset))
		return dev_err_probe(dev, PTR_ERR(hat->reset), "reset GPIO\n");
	for (i = 0; i < 50; i++) {
		ret = i2c_smbus_read_byte_data(client, CTL_VERSION);
		if (ret >= 0)
			break;
		msleep(10);
	}
	if (ret < 0)
		return dev_err_probe(dev, ret, "control processor not responding\n");
	if (ret < CTL_MIN_VERSION)
		return dev_err_probe(dev, -ENODEV, "firmware version %d, need %d or later\n",
				     ret, CTL_MIN_VERSION);
	dev_info(dev, "control processor firmware version %d\n", ret);

	hat->cs2000 = devm_i2c_new_dummy_device(dev, client->adapter, CS2000_ADDR);
	if (IS_ERR(hat->cs2000))
		return dev_err_probe(dev, PTR_ERR(hat->cs2000), "clock synthesizer address busy\n");
	ret = i2c_smbus_read_byte_data(hat->cs2000, 0x01);	/* device ID and revision */
	if (ret < 0)
		return dev_err_probe(dev, ret, "clock synthesizer not responding\n");

	/* Start at 48 kHz, as the bench setup did */
	ret = aes42hat_set_rate(hat, 48000);
	if (ret)
		return dev_err_probe(dev, ret, "initial clock setup failed\n");

	return devm_snd_soc_register_component(dev, &aes42hat_component, &aes42hat_dai, 1);
}

static const struct of_device_id aes42hat_of_match[] = {
	{ .compatible = "ypsiphon,aes42hat" },
	{ }
};
MODULE_DEVICE_TABLE(of, aes42hat_of_match);

static const struct i2c_device_id aes42hat_id[] = {
	{ "aes42hat" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, aes42hat_id);

static struct i2c_driver aes42hat_driver = {
	.driver = {
		.name = "aes42hat",
		.of_match_table = aes42hat_of_match,
	},
	.probe = aes42hat_probe,
	.id_table = aes42hat_id,
};
module_i2c_driver(aes42hat_driver);

MODULE_DESCRIPTION("ASoC codec driver for the AES42HAT");
MODULE_AUTHOR("Stefan Heinzmann");
MODULE_LICENSE("GPL");
