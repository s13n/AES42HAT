// SPDX-License-Identifier: GPL-2.0-only
/*
 * ASoC codec driver for the AES42HAT: 8 channels of AES3/AES42 in and out.
 *
 * The HAT's control processor (I2C 0x74, "board control") configures the
 * four SRC4392 transceivers. MCLK, from which the HAT derives the I2S bit
 * and word clocks, comes from the clock synthesizer CS2000 (I2C 0x4f) or,
 * on a Pi 5, from the host (see below).
 * The HAT is clock provider on the I2S bus, the host is consumer.
 *
 * MCLK is 512, 256 or 128 times the sampling rate (single, double, quad
 * rate); the driver tells the control processor the rate factor and the
 * MCLK frequency (board control 0x02, 0x14..0x17, firmware version 5).
 * Sampling rates are limited to 32..216 kHz (SRC4392); with the RP1 I2S
 * driver, ALSA offers the standard rates up to 192 kHz, taken as nominal
 * rates: the actual rate follows the clock source.
 *
 * The mixer control "Clock Source" selects the clock source:
 * - Internal: MCLK comes from the host, else the CS2000 synthesizes it from
 *   its 10 MHz reference; hw_params sets the sampling rate.
 * - AES A..D: MCLK comes from the host, steered by the user space servo
 *   aes42hat-ptpd so that the phase of the input stays constant. Else (no
 *   suitable host clock, or the servo isn't running) the recovered clock
 *   (RXCKO, divided by 8) of the channel's receiver drives RCLK, the CS2000's
 *   CLK_IN, and the CS2000 locks MCLK to it (hybrid PLL mode); falls back to
 *   the reference without CLK_IN.
 * - Word Clock: the word clock input J94 drives RCLK (wien-gpios).
 * - PTP: MCLK comes from the host, else the host clock "gpclk" (GPCLK2 on
 *   GPIO6 of the Pi, pin state "rclk-gpclk") drives RCLK at the sampling rate
 *   and the CS2000 locks to it; the application chooses the rate, as with
 *   Internal, and the user space servo aes42hat-ptpd steers the host's audio
 *   PLL or GPCLK2 to PTP time.
 * With AES or word clock the sampling rate is the nominal rate nearest to
 * the received one (within 4 %), and streams can only open at that rate.
 * The source can't change while a stream is open. "External Rate" shows
 * the nominal rate of an AES or word clock source (else "none"), "Sample
 * Rate" the nominal rate in effect; both are read-only enums ("48 kHz"), "Clock Locked" the lock state of the CS2000.
 * With MCLK from the host, it is that of the servo for an AES source, else always on.
 *
 * MCLK from the host (RP1 of the Pi 5 / CM5): the audio PLL, through clk_i2s
 * and GPCLK0 on GPIO4, all with integer dividers. It has less jitter than the
 * CS2000, but can't lock to RCLK, so the word clock source stays with the
 * CS2000, and AES sources need the servo, see "servo" below. Needs the clocks "mclk" (GPCLK0), "mclk-i2s" (clk_i2s) and "mclk-pll"
 * (the PLL's VCO) and the pin state "mclk-gpclk"; without them, if clk_i2s
 * is in use, or with the module parameter host_mclk=0, MCLK comes from the
 * CS2000. "Master Clock" shows which one it is. CLK_OUT of the CS2000
 * and GPIO4 are connected without a series resistor: only one of them may
 * drive, see aes42hat_host_mclk_on() and _off(). AUX_OUT (ACLK) stays on.
 *
 * Servo for AES sources: the sysfs attribute "servo" of the I2C device. The
 * servo writes its state at least once a second: "unlocked", "locked", or
 * "off" when it stops. Only while it does so, the driver takes MCLK from the
 * host for an AES source. If it stops, the PLL keeps its last frequency, and
 * the CS2000 takes over as soon as no stream is open (a change of the driver of
 * MCLK disturbs streams); the same the other way round when it starts. Reading
 * gives "off" when there is nothing to steer, else "run" or, in holdover,
 * "hold", then the channel, the nominal rate, a count of measurement windows,
 * and the phase (1/65536 frame) and deviation (0.01 ppm) of the latest one, "- -" if
 * invalid. poll() wakes up at every window.
 *
 * Per channel A..D: "AES x Phantom Power Switch", "AES x Remote Mode"
 * (AES42 mode 2 or 3), "AES x Mic Sync Switch" (mode 2 PLL), and read-only
 * "AES x Signal" (blocks received), "AES x Deviation" (received rate
 * against the transmitted one, 0.01 ppm; -32768: no signal), "AES x
 * Phantom Voltage" (0.1 V; reading it clears the channel's phantom fault
 * service request) and "AES x User Data" (user bits of the latest block
 * received, 24 bytes left, 24 right). "AES x Remote Command" (write-only)
 * sends up to 4 AES42 remote commands. Loopbacks, both off after a reset of
 * the controller: "AES x Transmit Source" chooses what the output sends (the
 * playback stream, or the channel's input after the SRC, after the receiver
 * or straight from the line receiver), "AES x Internal Loopback Switch" lets
 * the channel capture its own playback signal. "IEC958 Capture Default" and "IEC958 Playback Default"
 * with index 0..3 are the received and transmitted channel status.
 *
 * Phantom power stays off after boot, whatever alsactl has saved, unless "AES x Phantom Restore Switch" (default
 * off, saved by alsactl) is on.
 *
 * Transmitted channel status: the driver sets it at probe to AES3
 * professional format (no emphasis, two-channel mode, 24 bits) and keeps
 * the sampling frequency (byte 0 bits 6..7 or byte 4 bits 3..7) up to date
 * with the rate in effect, and the word length (byte 2 bits 0..5) with the
 * sample width of the playback stream; in consumer format (byte 0 bit 0
 * clear) it keeps byte 3 bits 0..3 and 7 instead. "IEC958 Playback Default"
 * sets the other fields ("IEC958 Playback Con Mask" / "Pro Mask" show
 * which), for both subchannels while "IEC958 Subchannel Link Playback
 * Switch" is on (default), else for the left one, and "IEC958 Right Playback
 * Default" for the right one. "IEC958 Right Capture Default" is the received
 * channel status of the right subchannel. The controller enters the CRCC (byte 23) from
 * firmware 7 on. At unbind the driver sets it back to zero, as the
 * controller leaves it, so the transmitted signal shows whether the driver
 * is in control.
 *
 * Receive path (firmware 6 or later): "AES x Capture Path" chooses SRC (the
 * SRC4392's sample rate converter always), Auto (the receiver output
 * directly while the input is synchronous) or Transparent (the receiver output
 * always, with slips while the input isn't synchronous). "AES x Frequency Lock" and
 * "AES x SRC Bypass" (read-only, with change notifications) report the
 * state. Frequency lock: input at the sampling rate in effect, receiver
 * locked, phase within the frame within +/-25 % (AES11) and moving by at
 * most 1/32 frame per measurement window,
 * for 4 successive windows; kept while the phase stays within that range and
 * moves by at most 1/8 frame per window, each loss is logged. The channels
 * are independent; a switch changes the delay of the channel by the SRC's
 * group delay (5 samples measured at 48 kHz).
 *
 * Mutes (firmware 12 or later): "AES x Capture Switch" and "AES x Playback
 * Switch", off = muted (ALSA's convention), mute the SRC4392's port A output
 * and its transmitter. They act at once and whatever the capture path. The
 * SRC's soft mute is a separate control, see below.
 *
 * SRC processing (firmware 13 or later): "AES x SRC Capture Volume", "AES x SRC
 * Capture Switch" (soft mute, off = muted), "AES x De-Emphasis", "AES x SRC Word
 * Length" and "AES x SRC Filter Delay" set the functions of the sample rate
 * converter. They only act while "AES x Capture Path" is SRC: the others ask
 * for the unprocessed input, so they are neutral then, bypassed or not. The controls keep their settings meanwhile. "AES x SRC
 * Input Rate" (read-only) is the input's rate in Hz as the converter measures
 * it, 0 without a signal.
 *
 * Receive errors (firmware 14 or later): "AES x Receive Errors" (read-only,
 * with change notifications) has 5 counts since the driver was loaded: parity
 * errors, coding errors, losses of receiver lock, invalid samples (validity
 * bit) and slips (samples repeated or lost with the SRC bypassed). They count
 * status readings with the error, not single errors: after an error, the
 * controller pauses for about a block. It discards phase, channel status and
 * user data of a block with parity or coding errors or loss of lock.
 *
 * Holdover: while an AES input is the clock source and its signal fails, the
 * driver runs MCLK from the internal reference, at the nominal rate as before
 * (from the host: at the last frequency), and locks to the input again when it is back. Otherwise the clock would
 * follow the receiver's recovered clock, which runs free at a wrong frequency
 * without a signal, and as MCLK is the receiver's reference, that would keep
 * it from locking to the signal again. The same if the CS2000 loses lock
 * because the received clock has too much jitter. "Clock Locked" is off
 * meanwhile.
 *
 * Optional GPIOs: reset-gpios is the control processor's reset (GPIO12 on
 * the Pi, active low), released at probe; while the driver holds it, ISP
 * flashing through the UART needs the driver unbound first (SWD flashing
 * is unaffected). wien-gpios enables the word clock input (GPIO5, active
 * low); without it, Word Clock can't be selected.
 *
 * Register descriptions: fw/Readme.md of the AES42HAT repository
 * ("Address 0x74 (Board control)"), CS2000-CP data sheet DS761, SRC4392
 * data sheet SBFS029D.
 */

#include <linux/bitrev.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <sound/asoundef.h>
#include <sound/control.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/tlv.h>

/* Board control registers (I2C 0x74) */
#define CTL_VERSION		0x01
#define CTL_RATE		0x02	/* bits 1..0 rate factor, bit 6 rejected, bit 7 WCLK running */
#define CTL_RATE_REJECTED	0x40
#define CTL_RCLK		0x03	/* bits 2..0 channel + 1 driving RCLK, bits 5..4 RXCKOD, bit 7 in effect */
#define CTL_RCLK_APPLIED	0x80
#define CTL_CONSOLE		0x0C	/* channel whose microphone console is on the UART, 0xFF none */
#define CTL_MCLK		0x14	/* 4 bytes, Hz, little endian */
#define CTL_MEAS		0x20	/* write: gate in 10 ms; read: status */
#define CTL_MEAS_BUSY		0x80
#define CTL_MEAS_VALID		0x40
#define CTL_MEAS_RES		0x21	/* 15 bytes of results */
#define CTL_CHANNEL(n)		(0x40 + 0x30 * (n))
#define CTL_CH_MODE		0x00	/* mode bits, see below */
#define CTL_CH_VPHANTOM		0x03	/* phantom voltage, 0.1 V; reading clears PHANTOM_FAULT */
#define CTL_CH_PHASE		0x04	/* 4 bytes, 0x80000000 when invalid */
#define CTL_CH_FREQ		0x08	/* 2 bytes, 0.01 ppm, 0x8000 when invalid */
#define CTL_CH_MEASCOUNT	0x0A	/* measurement windows, modulo 256, all channels (firmware 6) */
#define CTL_CH_RXPATH		0x20	/* receive path (firmware 6), see below */
#define RXPATH_BYPASS		0x01	/* port A takes the DIR output instead of the SRC output */
#define RXPATH_RXLOCK		0x40	/* read-only: receiver lock */
#define RXPATH_ACTIVE		0x80	/* read-only: bypass in effect */
#define CTL_RXPATH_VERSION	6
#define CTL_CH_MUTE		0x21	/* mute (firmware 12), see below */
#define MUTE_IN			0x01	/* port A output, what the host captures */
#define MUTE_OUT		0x02	/* transmitted audio data */
#define CTL_MUTE_VERSION	12
#define CTL_CH_SRC		0x22	/* SRC processing (firmware 13), 4 bytes: */
#define SRCSET_AUTODEM		0x20	/* byte 0: automatic de-emphasis */
#define SRCSET_DEM_SHIFT	3	/* byte 0: manual de-emphasis: off, 48, 44.1, 32 kHz */
					/* byte 0 bits 1..0: samples pre-buffered: 64, 32, 16, 8 */
#define SRCSET_MUTE		0x80	/* byte 1: soft mute; bits 1..0: word length */
					/* bytes 2, 3: attenuation, 0.5 dB */
#define CTL_SRC_VERSION		13
#define CTL_CH_RXERR		0x26	/* receive error counts (firmware 14), modulo 256, see below */
#define RXERR_PARITY		0
#define RXERR_CODING		1	/* then loss of lock, invalid samples, slips */
#define RXERR_COUNT		5
#define CTL_RXERR_VERSION	14
#define CTL_CH_AUTOMUTE		0x2B	/* automatic mute of the received signal (firmware 16): */
#define AUTOMUTE_NOLOCK		0x01	/* on loss of lock */
#define AUTOMUTE_NONAUDIO	0x02	/* data stream instead of audio */
#define AUTOMUTE_INVALID	0x04	/* samples marked as invalid */
#define CTL_CH_AUTOMUTED	0x2C	/* read-only: reasons in effect, bit 3 no channel status yet */
#define AUTOMUTE_REASONS	4
#define CTL_AUTOMUTE_VERSION	16
#define RXERR_FAULTY		4	/* readings per window that tell a faulty signal */
#define MODE_EXTLOOP		0x06	/* source of the transmitted signal, 2 bits */
#define MODE_EXTLOOP_SHIFT	1
#define MODE_INTLOOP		0x08	/* port A outputs its own input */
#define MODE_PHANTOM		0x10
#define MODE_REMOTE3		0x20	/* remote control mode 3 instead of mode 2 */
#define MODE_SYNC		0x80	/* mode 2 PLL (direct command 3) */
#define CTL_MIN_VERSION		5
#define SRC_ADDR(n)		(0x70 + (n))	/* SRC4392 register access through the controller */
#define SRC_PAGE		0x7f	/* page select: 0 control, 1 receive C/U, 2 transmit C/U */
#define SRC_INC			0x80	/* auto increment of the register address */
#define SRC_RATIO		0x32	/* 2 bytes: input to output rate, 5.11 bits, MSB first */
#define SRC_RXSTAT2		0x14	/* status of the latest receive interrupt */
#define RXSTAT2_UNLOCK		0x04	/* enabled from firmware 14 on */
#define SRC_RXSTAT1		0x13	/* bits 1..0 RXCKR: 1, 2, 3 = PLL2 output 128, 256, 512 fs */

/* CS2000 registers (I2C 0x4f) */
#define CS2000_ADDR		0x4f
#define CS2000_INCR		0x80	/* auto increment of the map address */
#define CS2000_DEVCTRL		0x02	/* bit 7 Unlock */
#define CS2000_DEVCFG1		0x03	/* bits 7..5 RModSel, 4..3 RSel, 2..1 AuxOutSrc, 0 EnDevCfg1 */
#define CS2000_DEVCFG2		0x04	/* bits 2..1 LockClk, 0 FracNSrc */
#define CS2000_GLOBAL		0x05	/* bit 3 Freeze, bit 0 EnDevCfg2 */
#define CS2000_RATIO(n)		(0x06 + 4 * (n))	/* 4 bytes, big endian */
#define CS2000_FUNC1		0x16	/* bit 7 ClkSkipEn, bits 4..3 RefClkDiv */
#define CS2000_FUNC2		0x17	/* bit 4 ClkOutUnl, bit 3 LFRatioCfg (12.20) */
#define CS2000_FUNC3		0x1e	/* bits 6..4 ClkIn_BW */
#define CS2000_UNLOCK		0x80
#define CS2000_CLKOUT_DIS	0x01	/* CLK_OUT (MCLK) high impedance; bit 1: the same for AUX_OUT */
#define CS2000_AUX_REF		0x00	/* AuxOutSrc: reference (ACLK for the controller) */
#define CS2000_AUX_CLKIN	0x02	/* AuxOutSrc: CLK_IN, for measuring RCLK */

#define AES42HAT_REF_HZ		10000000	/* CS2000 timing reference (crystal or 10 MHz input) */
#define AES42HAT_XOSC_HZ	50000000	/* crystal of the RP1, first parent of GPCLK0 */
#define AES42HAT_I2SCLK_MAX	50000000	/* limit of the RP1's clk_i2s */
#define AES42HAT_RATE_MIN	32000
#define AES42HAT_RATE_MAX	216000		/* SRC4392: MCLK at most 27.7 MHz, 128 fs */
#define AES42HAT_RXCKOD		8		/* RXCKO divider for AES sources: phase-exact lock */
#define AES42HAT_SNAP_PPM	40000		/* nominal rate window, 4 % */

/* Servo for AES sources: gone after this time without a report; its lock
 * state counts for less, since the source drifts away meanwhile */
#define AES42HAT_SERVO_TIMEOUT	(10 * HZ)
#define AES42HAT_SERVO_FRESH	(2 * HZ)
/* Deviation up to which the host follows a source: the controller measures it
 * up to 327 ppm. Beyond, the CS2000 does. */
#define AES42HAT_SERVO_PPM	250

/* Windows at another rate until the host takes it for a change of the source */
#define AES42HAT_RATE_WINDOWS	3

static bool host_mclk = true;
module_param(host_mclk, bool, 0644);
MODULE_PARM_DESC(host_mclk, "MCLK from the host's audio PLL, if available; from the next clock setup on (default: true)");

enum aes42hat_source {
	SRC_INTERNAL, SRC_AES_A, SRC_AES_B, SRC_AES_C, SRC_AES_D, SRC_WORDCLOCK, SRC_PTP,
};

/* Sources whose sampling rate the application chooses in hw_params */
static bool source_sets_rate(int src)
{
	return src == SRC_INTERNAL || src == SRC_PTP;
}

static const char * const aes42hat_source_texts[] = {
	"Internal", "AES A", "AES B", "AES C", "AES D", "Word Clock", "PTP",
};

static const unsigned int aes42hat_nominal_rates[] = {
	32000, 44100, 48000, 64000, 88200, 96000, 128000, 176400, 192000,
};

#define AES42HAT_CHANNELS	4

/*
 * SRC bypass policy: frequency lock while the receiver is locked, the input
 * has the sampling rate in effect (see aes42hat_rx_same_rate()), the phase
 * within the frame stays within +/-25 % (AES11), and the phase moves by at
 * most 1/32 frame from one window to the next (a source still pulling in
 * passes through the range), for this many successive measurement windows.
 * Lost at the first window without receiver lock, at another rate, out of
 * range, or with a step of more than 1/8 frame.
 */
#define AES42HAT_FLOCK_WINDOWS	4
#define AES42HAT_FLOCK_RANGE	16384	/* 1/65536 frame: 25 % */
#define AES42HAT_FLOCK_STEP	2048	/* 1/65536 frame: 1/32 frame per window, to acquire */
#define AES42HAT_FLOCK_HOLD	8192	/* 1/65536 frame: 1/8 frame per window, to keep */
#define AES42HAT_PHASE_WRAP	(192 * 65536)	/* the phase wraps at +/- half a block */
#define AES42HAT_RX_POLL_MS	50

/* Holdover: windows with a signal before locking to it again; doubled if that
 * fails or doesn't last, up to the maximum */
#define AES42HAT_HOLD_WINDOWS	4
#define AES42HAT_HOLD_MAX	64
#define AES42HAT_HOLD_STABLE	(10 * HZ)
/* A clean clock locks in 17..36 ms without a gap in MCLK; until it locks, MCLK
 * can be far too slow, which streams must not see for long */
#define AES42HAT_RELOCK_MS	100

/* "Capture Path": SRC always, bypass while frequency locked, bypass always */
enum aes42hat_path { PATH_SRC, PATH_AUTO, PATH_TRANSPARENT };

struct aes42hat_rx {
	enum aes42hat_path path;
	bool freq_lock;
	bool bypass;			/* bypass requested from the controller */
	unsigned int good;		/* successive windows meeting the criteria */
	s32 prev_phase;			/* phase of the previous window, if valid */
	bool prev_valid;
	s16 prev_dev;			/* deviation of that window, 0.01 ppm */
	struct snd_kcontrol *kc_lock, *kc_bypass, *kc_err, *kc_muted;	/* for change notifications */
	u8 automute;			/* AUTOMUTE_x: reasons to mute automatically */
	u8 muted;			/* those in effect, as last read */
	u32 err[RXERR_COUNT];		/* receive errors since probe */
	u8 err_prev[RXERR_COUNT];	/* the controller's counts, as last read */
	bool err_seen;			/* err_prev is valid */
	bool faulty;			/* continuing parity or coding errors in the latest window */
};

#define AES42HAT_VOL_MAX	255	/* 0 dB; 0.5 dB steps */

/* Settings of the SRC's processing, as the controls show them */
struct aes42hat_srcset {
	u8 vol[2];			/* left, right */
	u8 deemph, wordlen, delay;	/* enum items */
	u8 mute;			/* soft mute, 0 or 1 */
};

struct aes42hat {
	struct i2c_client *ctl;		/* control processor, board control */
	struct i2c_client *cs2000;	/* clock synthesizer */
	struct gpio_desc *reset;	/* control processor reset, optional */
	struct gpio_desc *wien;		/* word clock input enable, optional */
	struct clk *gpclk;		/* host clock that can drive RCLK (PTP), optional */
	struct clk *mclk_gp;		/* host clock that can drive MCLK (GPCLK0), optional */
	struct clk *mclk_i2s, *mclk_pll;	/* its parent, and the VCO of the audio PLL */
	/* RCLK and MCLK pins of the host: both inputs, gpclk on RCLK, mclk_gp on MCLK */
	struct pinctrl *pinctrl;
	struct pinctrl_state *pins_default, *pins_gpclk, *pins_mclk;
	bool gpclk_on;			/* gpclk enabled and driving RCLK */
	bool mclk_on;			/* mclk_gp enabled and driving MCLK, CLK_OUT of the CS2000 off */
	struct mutex lock;		/* serializes clock changes */
	unsigned int rate;		/* nominal sampling rate in effect */
	unsigned int mclk;		/* nominal MCLK in effect, Hz, 0 = unknown */
	u8 factor;			/* rate factor in effect: 1 single, 2 double, 3 quad */
	enum aes42hat_source source;
	unsigned int ext_rate;		/* nominal rate of the external source, 0 internal */
	bool holdover;			/* the AES source failed: MCLK from the reference */
	unsigned int hold_good;		/* successive windows with a signal in holdover */
	unsigned int hold_windows;	/* number of them to lock to it again */
	bool hold_unfit;		/* CS2000 can't lock to the signal: not again with streams */
	unsigned long lock_time;	/* jiffies when the AES source was locked to */
	int streams;			/* open substreams */
	bool servo_seen;		/* the servo reports: servo_time is valid */
	bool servo_locked;		/* as it reported last */
	unsigned long servo_time;	/* jiffies of that report */
	bool host_unfit;		/* the host can't follow the AES source: CS2000 */
	unsigned int other_rate;	/* successive windows at another rate, MCLK from the host */
	u32 windows;			/* measurement windows evaluated */
	bool ph_restore[AES42HAT_CHANNELS];	/* alsactl may switch phantom power on */
	bool has_rxpath;		/* firmware with the receive path register */
	bool has_mute;			/* firmware with the mute register */
	bool has_src;			/* firmware with the SRC processing registers */
	bool has_rxerr;			/* firmware with the receive error counts */
	bool has_automute;		/* firmware with the automatic mute */
	struct aes42hat_srcset srcset[AES42HAT_CHANNELS];
	struct aes42hat_rx rx[AES42HAT_CHANNELS];
	u8 meas_count;			/* measurement count last evaluated */
	bool meas_seen;
	struct snd_card *card;
	struct delayed_work rx_work;	/* SRC bypass policy, while the component is probed */
	/* transmitted channel status, ALSA bit order; [0] left, [1] right subchannel */
	u8 tx_cs[AES42HAT_CHANNELS][2][24];
	u8 tx_sent[AES42HAT_CHANNELS][2][24];	/* as last written to the controller */
	bool tx_valid[AES42HAT_CHANNELS];	/* tx_sent is valid */
	bool tx_link[AES42HAT_CHANNELS];	/* both subchannels from tx_cs[ch][0] */
	struct snd_kcontrol *kc_tx_right[AES42HAT_CHANNELS];	/* for change notifications */
	unsigned int tx_width;		/* sample width of the playback stream, 0 unknown */
	unsigned long remote_done[AES42HAT_CHANNELS];	/* jiffies: remote commands sent by then */
};

static void aes42hat_cs_sync(struct aes42hat *hat);
static int aes42hat_rx_same_rate(struct aes42hat *hat, int ch, s16 dev);

static unsigned int rate_mult(unsigned int rate)
{
	return rate <= 54000 ? 512 : rate <= 108000 ? 256 : 128;
}

static u8 rate_factor(unsigned int rate)
{
	unsigned int mult = rate_mult(rate);

	return mult == 512 ? 1 : mult == 256 ? 2 : 3;
}

/* --- control processor ------------------------------------------------- */

static int ctl_read(struct aes42hat *hat, u8 reg, u8 *buf, int n)
{
	int ret = i2c_smbus_read_i2c_block_data(hat->ctl, reg, n, buf);

	return ret < 0 ? ret : ret == n ? 0 : -EIO;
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

/*
 * Select the driver of RCLK: channel (0..3) RXCKO, or none (-1). The word
 * clock input buffer goes off first and comes on (wordclock) only once no
 * receiver drives RCLK any more: never two drivers on RCLK.
 */
static int ctl_select_rclk(struct aes42hat *hat, int channel, bool wordclock)
{
	u8 val = (channel >= 0 ? channel + 1 : 0) | (3 << 4);	/* RXCKOD 8 */
	int ret, i;

	if (hat->wien)
		gpiod_set_value_cansleep(hat->wien, 0);
	ret = i2c_smbus_write_byte_data(hat->ctl, CTL_RCLK, val);
	if (ret)
		return ret;
	for (i = 0; i < 100; i++) {
		ret = i2c_smbus_read_byte_data(hat->ctl, CTL_RCLK);
		if (ret < 0)
			return ret;
		if (ret & CTL_RCLK_APPLIED)
			break;
		usleep_range(5000, 6000);
	}
	if (!(ret & CTL_RCLK_APPLIED))
		return -ETIMEDOUT;
	if (wordclock && hat->wien)
		gpiod_set_value_cansleep(hat->wien, 1);
	return 0;
}

/* True if the controller's phase meter sees blocks from the channel's receiver. */
static int ctl_channel_receiving(struct aes42hat *hat, int channel)
{
	u8 buf[4];
	int ret = ctl_read(hat, CTL_CHANNEL(channel) + CTL_CH_PHASE, buf, sizeof(buf));

	if (ret)
		return ret;
	return !(buf[0] == 0 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0x80);
}

/* Page 0 registers of the SRC4392, from the controller's image. */
static int src_reg_read(struct aes42hat *hat, int channel, u8 reg, u8 *buf, int n)
{
	u8 page[2] = { SRC_PAGE, 0 }, start = SRC_INC | reg;
	struct i2c_msg msgs[] = {	/* one transfer, see src_cs_read() */
		{ .addr = SRC_ADDR(channel), .len = sizeof(page), .buf = page },
		{ .addr = SRC_ADDR(channel), .len = 1, .buf = &start },
		{ .addr = SRC_ADDR(channel), .flags = I2C_M_RD, .len = n, .buf = buf },
	};
	int ret = i2c_transfer(hat->ctl->adapter, msgs, ARRAY_SIZE(msgs));

	if (ret < 0)
		return ret;
	return ret == ARRAY_SIZE(msgs) ? 0 : -EIO;
}

/* RXCKR of the channel's receiver: PLL2 output in multiples of the received rate. */
static int src_rxckr_mult(struct aes42hat *hat, int channel)
{
	u8 val;
	int ret = src_reg_read(hat, channel, SRC_RXSTAT1, &val, 1);

	if (ret)
		return ret;
	switch (val & 0x03) {	/* data sheet, register 0x13 */
	case 1: return 128;
	case 2: return 256;
	case 3: return 512;
	default: return -EAGAIN;	/* rate not determined yet */
	}
}

/* --- clock synthesizer ------------------------------------------------- */

static int cs2000_write(struct aes42hat *hat, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(hat->cs2000, reg, val);
}

static int cs2000_write_ratio(struct aes42hat *hat, int n, u32 rud)
{
	u8 buf[4] = { rud >> 24, rud >> 16, rud >> 8, rud };

	return i2c_smbus_write_i2c_block_data(hat->cs2000, CS2000_RATIO(n) | CS2000_INCR,
					      sizeof(buf), buf);
}

/* 12.20 representation of num / den, R-Mod 1 */
static u32 cs2000_rud(u64 num, u64 den)
{
	return (u32)div64_u64((num << 20) + den / 2, den);
}

/* Wait for lock; Unlock is sticky until read, so two clean reads in a row. */
static int cs2000_wait_lock(struct aes42hat *hat, unsigned int timeout_ms)
{
	unsigned int t;
	int ret, good = 0;

	for (t = 0; t < timeout_ms; t += 5) {
		usleep_range(5000, 6000);
		ret = i2c_smbus_read_byte_data(hat->cs2000, CS2000_DEVCTRL);
		if (ret < 0)
			return ret;
		good = (ret & CS2000_UNLOCK) ? 0 : good + 1;
		if (good >= 2)
			return 0;
	}
	return -ETIMEDOUT;
}

static int cs2000_locked(struct aes42hat *hat)
{
	int a = i2c_smbus_read_byte_data(hat->cs2000, CS2000_DEVCTRL);
	int b = i2c_smbus_read_byte_data(hat->cs2000, CS2000_DEVCTRL);

	if (a < 0)
		return a;
	if (b < 0)
		return b;
	return !(b & CS2000_UNLOCK);
}

/*
 * Switch CLK_OUT, the CS2000's driver of MCLK; AUX_OUT stays on. Reads back,
 * since the host may only drive MCLK when CLK_OUT is off for certain.
 */
static int cs2000_output(struct aes42hat *hat, bool on)
{
	int ret = cs2000_write(hat, CS2000_DEVCTRL, on ? 0 : CS2000_CLKOUT_DIS);

	if (ret)
		return ret;
	ret = i2c_smbus_read_byte_data(hat->cs2000, CS2000_DEVCTRL);
	if (ret < 0)
		return ret;
	return !(ret & CS2000_CLKOUT_DIS) == on ? 0 : -EIO;
}

/* Lock times: from the reference 1..3 ms; from CLK_IN 100..200 periods, plus the loop */
#define CS2000_TIMEOUT_REF	250
#define CS2000_TIMEOUT_CLKIN(hz)	(1000 + 300000 / max(hz, 300u))

/*
 * Program the CS2000: as frequency synthesizer from the reference
 * (clkin_num == 0), or in hybrid PLL mode with MCLK = clkin_num / clkin_den
 * times CLK_IN, the static ratio as fallback without CLK_IN. A change of
 * the ratio makes the CS2000 lose lock and acquire it again (data sheet
 * 5.6.2): fine at a clock change, never done while steering. Waits for the
 * lock for up to timeout_ms.
 */
static int cs2000_setup(struct aes42hat *hat, unsigned int mclk, u64 clkin_num, u64 clkin_den,
			unsigned int clkin_hz, unsigned int timeout_ms)
{
	bool hybrid = clkin_num != 0;
	int ret;

	ret = cs2000_write(hat, CS2000_GLOBAL, 0x09);			/* Freeze, EnDevCfg2 */
	if (!ret)
		ret = cs2000_write_ratio(hat, 0, cs2000_rud(mclk, AES42HAT_REF_HZ));
	if (!ret && hybrid)
		ret = cs2000_write_ratio(hat, 1, cs2000_rud(clkin_num, clkin_den));
	if (!ret && hybrid)
		ret = cs2000_write(hat, CS2000_FUNC3, 0x00);		/* ClkIn_BW 1 Hz */
	if (!ret)	/* RefClkDiv as before; clock skipping for CLK_IN below 80 kHz */
		ret = cs2000_write(hat, CS2000_FUNC1, 0x10 | (hybrid && clkin_hz < 80000 ? 0x80 : 0));
	if (!ret)	/* ClkOutUnl: MCLK keeps running while locking; CLK_IN ratio in 12.20 */
		ret = cs2000_write(hat, CS2000_FUNC2, 0x18);
	if (!ret)	/* R-Mod 1, Ratio 0 static, AuxOutSrc reference */
		ret = cs2000_write(hat, CS2000_DEVCFG1, CS2000_AUX_REF | 0x01);
	if (!ret)	/* LockClk 1 + FracNSrc dynamic for CLK_IN, else static */
		ret = cs2000_write(hat, CS2000_DEVCFG2, hybrid ? 0x03 : 0x00);
	if (!ret)
		ret = cs2000_write(hat, CS2000_GLOBAL, 0x01);		/* unfreeze */
	if (ret)
		return ret;
	return cs2000_wait_lock(hat, timeout_ms);
}

/*
 * Measure RCLK with the control processor: its CLKOUT counts ACLK, which
 * the CS2000 switches to CLK_IN for the measurement. The result is relative
 * to the transmit frame rate, i.e. to the nominal rate in effect from the
 * reference. Returns Hz or a negative error.
 */
static long long aes42hat_measure_rclk(struct aes42hat *hat)
{
	u8 r[15];
	u32 cycles, ticks, ref_ticks;
	u16 ref_blocks;
	int ret, ret2, i;

	ret = cs2000_write(hat, CS2000_DEVCFG1, CS2000_AUX_CLKIN | 0x01);
	if (ret)
		return ret;
	ret = i2c_smbus_write_byte_data(hat->ctl, CTL_MEAS, 10);	/* gate 100 ms */
	for (i = 0; !ret && i < 100; i++) {
		msleep(20);
		ret = i2c_smbus_read_byte_data(hat->ctl, CTL_MEAS);
		if (ret >= 0 && !(ret & CTL_MEAS_BUSY))
			break;
		if (ret >= 0)
			ret = 0;
	}
	ret2 = cs2000_write(hat, CS2000_DEVCFG1, CS2000_AUX_REF | 0x01);
	if (ret < 0)
		return ret;
	if (ret2)
		return ret2;
	if (ret & CTL_MEAS_BUSY)
		return -ETIMEDOUT;
	if (!(ret & CTL_MEAS_VALID))
		return -ENOLINK;	/* no signal, or too slow */
	ret = ctl_read(hat, CTL_MEAS_RES, r, sizeof(r));
	if (ret)
		return ret;
	ref_blocks = r[1] | r[2] << 8;
	cycles = get_unaligned_le32(&r[3]);
	ticks = get_unaligned_le32(&r[7]);
	ref_ticks = get_unaligned_le32(&r[11]);
	if (!ref_blocks || !ticks)
		return -EIO;
	/* RCLK = cycles / ticks * ref_ticks / (ref_blocks * 192) * rate */
	return div64_u64((u64)cycles * ref_ticks * hat->rate, (u64)ticks * ref_blocks * 192);
}

static unsigned int aes42hat_nominal(long long hz)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(aes42hat_nominal_rates); i++) {
		long long n = aes42hat_nominal_rates[i];

		if (abs(hz - n) * 1000000 <= n * AES42HAT_SNAP_PPM)
			return n;
	}
	return 0;
}

/* --- clock management -------------------------------------------------- */

/* Stop the host's clock on RCLK and return the pin to an input. */
static void aes42hat_gpclk_off(struct aes42hat *hat)
{
	if (!hat->gpclk_on)
		return;
	pinctrl_select_state(hat->pinctrl, hat->pins_default);
	clk_disable_unprepare(hat->gpclk);
	hat->gpclk_on = false;
}

/*
 * Set up the host's clock for MCLK, without enabling it. For clk_i2s, the RP1
 * clock driver picks the lowest VCO frequency from 800 MHz on that divides
 * down to the rate with integers. Doubling it roughly halves the jitter
 * (measured 2026-12-23); GPCLK0 divides by 2 then. Its divider is set
 * while the crystal is its parent: asked for MCLK itself, the clock driver may
 * choose pll_sys with a fractional divider (exact for 16.384 MHz), which has
 * a lot of jitter.
 */
static int aes42hat_host_mclk_rate(struct aes42hat *hat, unsigned int mclk)
{
	unsigned int div = 2 * mclk <= AES42HAT_I2SCLK_MAX ? 2 : 1;
	unsigned long hz;
	int ret;

	ret = clk_set_rate(hat->mclk_i2s, mclk);
	if (!ret && div == 2)
		ret = clk_set_rate(hat->mclk_pll, 2 * clk_get_rate(hat->mclk_pll));
	if (!ret)
		ret = clk_set_rate(hat->mclk_gp, AES42HAT_XOSC_HZ / div);
	if (!ret)
		ret = clk_set_parent(hat->mclk_gp, hat->mclk_i2s);
	if (ret)
		return ret;
	hz = clk_get_rate(hat->mclk_gp);
	if (!clk_is_match(clk_get_parent(hat->mclk_gp), hat->mclk_i2s) ||
	    abs((long)hz - (long)mclk) > mclk / 1000000) {
		dev_warn(&hat->ctl->dev, "host clock gives %lu Hz instead of %u Hz\n", hz, mclk);
		return -ERANGE;
	}
	return 0;
}

/*
 * MCLK back to the CS2000, which has to be set up already: release the pin
 * first, then switch CLK_OUT on. Also makes sure of CLK_OUT if the host
 * doesn't drive MCLK (e.g. left off by a crash).
 */
static int aes42hat_host_mclk_off(struct aes42hat *hat)
{
	int ret;

	if (hat->mclk_on) {
		ret = pinctrl_select_state(hat->pinctrl, hat->pins_default);
		if (ret)	/* still driving: CLK_OUT must stay off */
			return ret;
		clk_rate_exclusive_put(hat->mclk_gp);
		clk_disable_unprepare(hat->mclk_gp);
		hat->mclk_on = false;
	}
	return cs2000_output(hat, true);
}

/*
 * MCLK from the host: CLK_OUT of the CS2000 off, verified, before the pin
 * drives. On an error, the host doesn't drive, and MCLK may be off: the caller
 * falls back to the CS2000. At a change of the rate, MCLK pauses.
 */
static int aes42hat_host_mclk_on(struct aes42hat *hat, unsigned int mclk)
{
	int ret;

	if (!host_mclk || !hat->pins_mclk)
		return -ENODEV;
	if (hat->mclk_on) {
		ret = pinctrl_select_state(hat->pinctrl, hat->pins_default);
		if (ret)
			return ret;
		clk_rate_exclusive_put(hat->mclk_gp);
		clk_disable_unprepare(hat->mclk_gp);
		hat->mclk_on = false;
	} else if (__clk_is_enabled(hat->mclk_i2s)) {
		return -EBUSY;		/* clock of an I2S interface of the host */
	}
	aes42hat_gpclk_off(hat);	/* RCLK isn't needed; the pin state covers both pins */
	ret = aes42hat_host_mclk_rate(hat, mclk);
	if (ret)
		return ret;
	ret = clk_rate_exclusive_get(hat->mclk_gp);	/* nobody else changes the PLL */
	if (ret)
		return ret;
	ret = clk_prepare_enable(hat->mclk_gp);
	if (ret)
		goto unprotect;
	ret = cs2000_output(hat, false);
	if (ret)
		goto disable;
	ret = pinctrl_select_state(hat->pinctrl, hat->pins_mclk);
	if (ret) {
		pinctrl_select_state(hat->pinctrl, hat->pins_default);
		goto disable;
	}
	hat->mclk_on = true;
	return 0;

disable:
	clk_disable_unprepare(hat->mclk_gp);
unprotect:
	clk_rate_exclusive_put(hat->mclk_gp);
	return ret;
}

/* MCLK from the CS2000 and its reference, rate set by the caller. */
static int aes42hat_set_reference(struct aes42hat *hat, unsigned int rate)
{
	unsigned int mclk = rate * rate_mult(rate);
	u8 factor = rate_factor(rate);
	struct device *dev = &hat->ctl->dev;
	int ret;

	ret = ctl_set_clock(hat, factor, mclk);
	if (ret) {
		dev_err(dev, "control processor refused %u Hz (MCLK %u Hz): %d\n", rate, mclk, ret);
		return ret;
	}
	ret = cs2000_setup(hat, mclk, 0, 1, 0, CS2000_TIMEOUT_REF);
	if (!ret)
		ret = aes42hat_host_mclk_off(hat);
	if (ret) {
		dev_err(dev, "clock synthesizer: MCLK %u Hz failed: %d\n", mclk, ret);
		hat->mclk = 0;
		return ret;
	}
	hat->rate = rate;
	hat->mclk = mclk;
	hat->factor = factor;
	dev_dbg(dev, "reference, %u Hz: MCLK %u Hz, rate factor %u\n", rate, mclk, factor);
	aes42hat_cs_sync(hat);
	return 0;
}

/* MCLK from the host, for Internal and PTP; -ENODEV if it can't provide it */
static int aes42hat_set_host(struct aes42hat *hat, unsigned int rate)
{
	unsigned int mclk = rate * rate_mult(rate);
	u8 factor = rate_factor(rate);
	struct device *dev = &hat->ctl->dev;
	int ret;

	if (!host_mclk || !hat->pins_mclk)
		return -ENODEV;
	ret = ctl_set_clock(hat, factor, mclk);
	if (!ret)
		ret = aes42hat_host_mclk_on(hat, mclk);
	if (ret) {
		dev_warn(dev, "no MCLK of %u Hz from the host (%d), using the clock synthesizer\n",
			 mclk, ret);
		hat->mclk = 0;
		return ret;
	}
	hat->rate = rate;
	hat->mclk = mclk;
	hat->factor = factor;
	dev_dbg(dev, "host, %u Hz: MCLK %u Hz, rate factor %u\n", rate, mclk, factor);
	aes42hat_cs_sync(hat);
	return 0;
}

/* Internal clock: from the host if it can, else from the CS2000 */
static int aes42hat_set_internal(struct aes42hat *hat, unsigned int rate)
{
	return aes42hat_set_host(hat, rate) ? aes42hat_set_reference(hat, rate) : 0;
}

/* The servo for AES sources has reported within the given time */
static bool aes42hat_servo_alive(const struct aes42hat *hat, unsigned long within)
{
	return READ_ONCE(hat->servo_seen) &&
	       time_before(jiffies, READ_ONCE(hat->servo_time) + within);
}

/* Whether the host can make MCLK for an AES source, i.e. steered by the servo */
static bool aes42hat_host_follows(const struct aes42hat *hat)
{
	return host_mclk && hat->pins_mclk && hat->has_rxpath && !hat->host_unfit &&
	       aes42hat_servo_alive(hat, AES42HAT_SERVO_TIMEOUT);
}

/*
 * Lock to an external source; called with hat->lock held. With resume, the
 * clock is in holdover: streams may be running, so the rate can only change
 * without them. An AES source is followed by the host if possible: the driver
 * then only sets the nominal rate, and the servo does the rest.
 */
static int aes42hat_lock_external(struct aes42hat *hat, enum aes42hat_source src, bool resume)
{
	struct device *dev = &hat->ctl->dev;
	int channel = src == SRC_WORDCLOCK ? -1 : src - SRC_AES_A;
	bool host = channel >= 0 && (resume ? hat->mclk_on : aes42hat_host_follows(hat));
	unsigned int nominal, mclk, rx_mult = 0;
	u64 num, den;
	long long rclk, fs;
	int ret;

	if (src == SRC_WORDCLOCK && !hat->wien)
		return -ENODEV;
	/* Measure against the clock that is going to follow the source */
	if (host && !hat->mclk_on && aes42hat_set_host(hat, hat->rate ?: 48000)) {
		hat->host_unfit = true;
		host = false;
	}
	if (!resume && !host) {
		ret = aes42hat_set_reference(hat, hat->rate ?: 48000);
		if (ret)
			return ret;
	}
	if (channel >= 0) {
		ret = ctl_channel_receiving(hat, channel);
		if (ret <= 0) {
			dev_info(dev, "%s: no signal\n", aes42hat_source_texts[src]);
			return ret ?: -ENOLINK;
		}
	}
	ret = ctl_select_rclk(hat, channel, src == SRC_WORDCLOCK);
	if (ret)
		return ret;
	msleep(20);
	rclk = aes42hat_measure_rclk(hat);
	if (rclk <= 0) {
		dev_info(dev, "%s: no RCLK (%lld)\n", aes42hat_source_texts[src], rclk);
		return rclk ?: -ENOLINK;
	}
	if (channel >= 0) {
		ret = src_rxckr_mult(hat, channel);
		if (ret < 0) {
			dev_info(dev, "%s: receiver rate not determined (%d)\n",
				 aes42hat_source_texts[src], ret);
			return ret;
		}
		rx_mult = ret;
		fs = rclk * AES42HAT_RXCKOD / rx_mult;
	} else {
		fs = rclk;
	}
	nominal = aes42hat_nominal(fs);
	if (!nominal) {
		dev_info(dev, "%s: %lld Hz matches no nominal rate\n", aes42hat_source_texts[src], fs);
		return -ERANGE;
	}
	if (resume && nominal != hat->rate && hat->streams)
		return -EBUSY;
	if (host && abs(fs - nominal) * 1000000 > (long long)nominal * AES42HAT_SERVO_PPM) {
		if (resume && hat->streams)
			return -EBUSY;
		dev_info(dev, "%s: %lld Hz is too far off for the host's clock\n",
			 aes42hat_source_texts[src], fs);
		hat->host_unfit = true;
	} else if (host) {
		if (nominal == hat->rate || !aes42hat_set_host(hat, nominal)) {
			hat->ext_rate = nominal;
			dev_info(dev, "%s: %lld Hz received, nominal %u Hz, MCLK from the host\n",
				 aes42hat_source_texts[src], fs, nominal);
			return ctl_select_rclk(hat, -1, false);	/* RCLK was for the measurement */
		}
		hat->host_unfit = true;
	}
	if (host) {		/* it can't follow: go on with the CS2000 */
		ret = aes42hat_set_reference(hat, hat->rate);
		if (ret)
			return ret;
	}
	mclk = nominal * rate_mult(nominal);
	/* MCLK / RCLK: mult * RXCKOD / rx_mult for AES, mult for the word clock */
	num = channel >= 0 ? (u64)rate_mult(nominal) * AES42HAT_RXCKOD : rate_mult(nominal);
	den = channel >= 0 ? rx_mult : 1;
	if (!resume || nominal != hat->rate) {
		ret = ctl_set_clock(hat, rate_factor(nominal), mclk);
		if (ret)
			return ret;
	}
	ret = cs2000_setup(hat, mclk, num, den, (unsigned int)rclk,
			   resume ? AES42HAT_RELOCK_MS : CS2000_TIMEOUT_CLKIN((unsigned int)rclk));
	if (ret) {
		if (resume)
			hat->hold_unfit = true;
		dev_err(dev, "%s: clock synthesizer didn't lock: %d\n", aes42hat_source_texts[src], ret);
		return ret;
	}
	hat->rate = nominal;
	hat->mclk = mclk;
	hat->factor = rate_factor(nominal);
	hat->ext_rate = nominal;
	dev_info(dev, "%s: %lld Hz received, nominal %u Hz, MCLK = %llu/%llu x RCLK (%lld Hz)\n",
		 aes42hat_source_texts[src], fs, nominal, num, den, rclk);
	aes42hat_cs_sync(hat);
	return 0;
}

/*
 * MCLK from the reference, all else as it is; called with hat->lock held. MCLK
 * from the host goes on as it is: the servo stops steering in holdover.
 */
static void aes42hat_hold(struct aes42hat *hat)
{
	int ret = 0;

	if (!hat->mclk_on)
		ret = cs2000_setup(hat, hat->mclk, 0, 1, 0, CS2000_TIMEOUT_REF);
	if (!ret)
		ret = ctl_select_rclk(hat, -1, false);
	if (ret)
		dev_warn_ratelimited(&hat->ctl->dev, "holdover: clock setup failed: %d\n", ret);
	hat->holdover = true;
	hat->hold_good = 0;
	hat->other_rate = 0;
}

/*
 * Without streams, change between the host and the CS2000 when the servo has
 * started or stopped (hat->lock held). Returns true if it did.
 */
static bool aes42hat_change_follower(struct aes42hat *hat)
{
	bool follows = aes42hat_host_follows(hat);
	int ret;

	if (hat->streams || follows == hat->mclk_on || (hat->holdover && follows))
		return false;
	dev_info(&hat->ctl->dev, "%s: servo %s\n", aes42hat_source_texts[hat->source],
		 follows ? "is running, MCLK from the host" : "stopped, MCLK from the clock synthesizer");
	ret = aes42hat_lock_external(hat, hat->source, false);
	if (ret && follows) {
		hat->host_unfit = true;
		ret = aes42hat_lock_external(hat, hat->source, false);
	}
	hat->holdover = false;
	hat->hold_unfit = false;
	hat->lock_time = jiffies;
	if (ret)
		aes42hat_hold(hat);
	return true;
}

/*
 * Watch the AES input that is the clock source (hat->lock held); window tells
 * that a measurement window has been evaluated.
 */
static void aes42hat_watch_source(struct aes42hat *hat, bool window)
{
	struct device *dev = &hat->ctl->dev;
	const struct aes42hat_rx *r;
	bool lost, unfit = false, changed = false;
	int ch, ret;
	u8 st;

	if (hat->source < SRC_AES_A || hat->source > SRC_AES_D)
		return;
	if (aes42hat_change_follower(hat))
		return;
	ch = hat->source - SRC_AES_A;
	r = &hat->rx[ch];
	if (!hat->holdover) {
		/* UNLOCK stays in the image until the next block arrives */
		lost = hat->has_rxerr && !src_reg_read(hat, ch, SRC_RXSTAT2, &st, 1) &&
		       (st & RXSTAT2_UNLOCK);
		/*
		 * The host doesn't follow by itself when the source changes its rate.
		 * The receiver keeps its lock at a change by a factor of 2.
		 */
		if (hat->mclk_on && window) {
			if (r->prev_valid && aes42hat_rx_same_rate(hat, ch, r->prev_dev) == 0)
				hat->other_rate++;
			else
				hat->other_rate = 0;
			changed = hat->other_rate >= AES42HAT_RATE_WINDOWS;
		}
		if (!lost && !changed && !(window && !r->prev_valid && !r->faulty)) {
			/* a receiver can follow jitter that is too much for the CS2000 */
			unfit = !hat->mclk_on && cs2000_locked(hat) == 0;
			if (!unfit)
				return;
		}
		if (time_before(jiffies, hat->lock_time + AES42HAT_HOLD_STABLE))
			hat->hold_windows = min(2 * hat->hold_windows, AES42HAT_HOLD_MAX);
		else
			hat->hold_windows = AES42HAT_HOLD_WINDOWS;
		aes42hat_hold(hat);
		hat->hold_unfit = unfit;
		dev_info(dev, "%s: %s, %s meanwhile\n",
			 aes42hat_source_texts[hat->source],
			 unfit ? "clock synthesizer lost lock" :
			 changed ? "other sampling rate" : "signal lost",
			 hat->mclk_on ? "holding the frequency" : "clock from the reference");
		return;
	}
	if (!window)
		return;
	hat->hold_good = r->prev_valid ? hat->hold_good + 1 : 0;
	if (!r->prev_valid && !r->faulty) {	/* gone: may be another one when it is back */
		hat->hold_unfit = false;
		hat->host_unfit = false;
	}
	if (hat->hold_good < hat->hold_windows)
		return;
	if (hat->hold_unfit && hat->streams)	/* each attempt disturbs them */
		return;
	ret = aes42hat_lock_external(hat, hat->source, true);
	if (!ret) {
		hat->holdover = false;
		hat->lock_time = jiffies;
		return;
	}
	dev_info_ratelimited(dev, "%s: locking to it again failed: %d\n",
			     aes42hat_source_texts[hat->source], ret);
	if (!hat->streams && !hat->mclk_on)	/* the rate may have been changed */
		aes42hat_set_reference(hat, hat->rate);
	aes42hat_hold(hat);
	hat->hold_windows = min(2 * hat->hold_windows, AES42HAT_HOLD_MAX);
}

/*
 * PTP: MCLK comes from the host if it can provide it. Else the host's clock
 * GPCLK2 drives RCLK at the sampling rate, and the CS2000 locks MCLK to it
 * (hybrid PLL mode, MCLK = 512, 256 or 128 times RCLK). A user space servo
 * (aes42hat-ptpd) steers the host's audio PLL or GPCLK2 to PTP time; the driver
 * only sets them up for the nominal rate. Called with hat->lock held.
 */
static int aes42hat_set_ptp(struct aes42hat *hat, unsigned int rate)
{
	unsigned int mclk = rate * rate_mult(rate);
	u8 factor = rate_factor(rate);
	struct device *dev = &hat->ctl->dev;
	int ret;

	/* never two drivers on RCLK: receivers and word clock input off first */
	ret = ctl_select_rclk(hat, -1, false);
	if (ret)
		return ret;
	if (!aes42hat_set_host(hat, rate)) {
		dev_info(dev, "PTP: %u Hz, MCLK %lu Hz from the host\n",
			 rate, clk_get_rate(hat->mclk_gp));
		return 0;
	}
	if (!hat->gpclk || !hat->pins_gpclk)
		return -ENODEV;
	/* the pin state for GPCLK2 releases MCLK: hand it over properly before */
	ret = aes42hat_host_mclk_off(hat);
	if (ret)
		return ret;
	ret = clk_set_rate(hat->gpclk, rate);
	if (ret)
		return ret;
	if (!hat->gpclk_on) {
		ret = clk_prepare_enable(hat->gpclk);
		if (ret)
			return ret;
		ret = pinctrl_select_state(hat->pinctrl, hat->pins_gpclk);
		if (ret) {
			clk_disable_unprepare(hat->gpclk);
			return ret;
		}
		hat->gpclk_on = true;
	}
	ret = ctl_set_clock(hat, factor, mclk);
	if (!ret)
		ret = cs2000_setup(hat, mclk, rate_mult(rate), 1, rate,
				   CS2000_TIMEOUT_CLKIN(rate));
	if (ret) {
		dev_err(dev, "PTP: clock setup for %u Hz failed: %d\n", rate, ret);
		aes42hat_gpclk_off(hat);
		hat->mclk = 0;
		return ret;
	}
	hat->rate = rate;
	hat->mclk = mclk;
	hat->factor = factor;
	dev_info(dev, "PTP: %u Hz, host clock %lu Hz on RCLK, MCLK = %u x RCLK\n",
		 rate, clk_get_rate(hat->gpclk), rate_mult(rate));
	aes42hat_cs_sync(hat);
	return 0;
}

static int aes42hat_set_source(struct aes42hat *hat, enum aes42hat_source src)
{
	int ret;

	mutex_lock(&hat->lock);
	if (hat->streams) {
		ret = -EBUSY;
		goto out;
	}
	hat->host_unfit = false;
	WRITE_ONCE(hat->servo_locked, false);
	if (src != SRC_PTP)
		aes42hat_gpclk_off(hat);
	if (src == SRC_INTERNAL) {
		ret = ctl_select_rclk(hat, -1, false);
		if (!ret)
			ret = aes42hat_set_internal(hat, hat->rate ?: 48000);
	} else if (src == SRC_PTP) {
		ret = aes42hat_set_ptp(hat, hat->rate ?: 48000);
		if (ret)
			aes42hat_set_internal(hat, hat->rate ?: 48000);
	} else {
		ret = aes42hat_lock_external(hat, src, false);
		if (ret) {	/* back to the internal clock */
			ctl_select_rclk(hat, -1, false);
			aes42hat_set_internal(hat, hat->rate ?: 48000);
		}
	}
	if (!ret)
		hat->source = src;
	else
		hat->source = SRC_INTERNAL;
	hat->holdover = false;
	hat->hold_unfit = false;
	hat->hold_windows = AES42HAT_HOLD_WINDOWS;
	hat->lock_time = jiffies;
	if (source_sets_rate(hat->source))
		hat->ext_rate = 0;
out:
	mutex_unlock(&hat->lock);
	return ret;
}

/* --- mixer controls ------------------------------------------------------ */

static struct aes42hat *kctl_hat(struct snd_kcontrol *kcontrol)
{
	return snd_soc_component_get_drvdata(snd_kcontrol_chip(kcontrol));
}

static int aes42hat_source_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.enumerated.item[0] = kctl_hat(kcontrol)->source;
	return 0;
}

static int aes42hat_source_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	unsigned int src = uc->value.enumerated.item[0];
	int ret;

	if (src >= ARRAY_SIZE(aes42hat_source_texts))
		return -EINVAL;
	ret = aes42hat_set_source(hat, src);
	return ret ?: 1;
}

/*
 * "Console Channel": the microphone whose console (SCHOEPS console mode) the
 * controller connects to its UART. Deselecting it ends console mode.
 */
static const char * const aes42hat_console_texts[] = { "Off", "AES A", "AES B", "AES C", "AES D" };

static int aes42hat_console_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	u8 v;
	int ret;

	mutex_lock(&hat->lock);
	ret = ctl_read(hat, CTL_CONSOLE, &v, 1);
	mutex_unlock(&hat->lock);
	if (ret)
		return ret;
	uc->value.enumerated.item[0] = v < 4 ? v + 1 : 0;
	return 0;
}

static int aes42hat_console_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	unsigned int item = uc->value.enumerated.item[0];
	int ret;

	if (item >= ARRAY_SIZE(aes42hat_console_texts))
		return -EINVAL;
	mutex_lock(&hat->lock);
	ret = i2c_smbus_write_byte_data(hat->ctl, CTL_CONSOLE, item ? item - 1 : 0xff);
	mutex_unlock(&hat->lock);
	return ret ?: 1;
}

/*
 * "External Rate" and "Sample Rate" are read-only enums whose texts carry
 * the unit, so that generic mixers show text instead of a slider: "none"
 * (0), the nominal rates, "other" for a rate outside the list.
 */
static const char * const aes42hat_rate_texts[] = {
	"none", "32 kHz", "44.1 kHz", "48 kHz", "64 kHz", "88.2 kHz", "96 kHz",
	"128 kHz", "176.4 kHz", "192 kHz", "other",
};

static_assert(ARRAY_SIZE(aes42hat_rate_texts) == ARRAY_SIZE(aes42hat_nominal_rates) + 2);

static int aes42hat_rate_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	return snd_ctl_enum_info(uinfo, 1, ARRAY_SIZE(aes42hat_rate_texts), aes42hat_rate_texts);
}

static unsigned int rate_item(unsigned int rate)
{
	int i;

	if (!rate)
		return 0;
	for (i = 0; i < ARRAY_SIZE(aes42hat_nominal_rates); i++)
		if (aes42hat_nominal_rates[i] == rate)
			return i + 1;
	return ARRAY_SIZE(aes42hat_rate_texts) - 1;
}

static int aes42hat_ext_rate_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.enumerated.item[0] = rate_item(kctl_hat(kcontrol)->ext_rate);
	return 0;
}

static int aes42hat_rate_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.enumerated.item[0] = rate_item(kctl_hat(kcontrol)->rate);
	return 0;
}

static int aes42hat_locked_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ret;

	if (!READ_ONCE(hat->mclk_on))
		ret = cs2000_locked(hat);
	else if (source_sets_rate(READ_ONCE(hat->source)))
		ret = 1;
	else
		ret = READ_ONCE(hat->servo_locked) && aes42hat_servo_alive(hat, AES42HAT_SERVO_FRESH);
	if (ret < 0)
		return ret;
	/* in holdover, it is locked to the reference, not to the source */
	uc->value.integer.value[0] = ret && !READ_ONCE(hat->holdover);
	return 0;
}

/* "Master Clock": what drives MCLK; aes42hat-ptpd steers accordingly */
static const char * const aes42hat_mclk_texts[] = { "CS2000", "Host" };

static int aes42hat_mclk_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	return snd_ctl_enum_info(uinfo, 1, ARRAY_SIZE(aes42hat_mclk_texts), aes42hat_mclk_texts);
}

static int aes42hat_mclk_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.enumerated.item[0] = READ_ONCE(kctl_hat(kcontrol)->mclk_on);
	return 0;
}

/* --- channel controls ------------------------------------------------------ */

/*
 * private_value of a channel control: channel in bits 15..8, kind or mode
 * bit in bits 7..0.
 */
#define CH_PV(ch, x)		((ch) << 8 | (x))
#define PV_CH(pv)		((int)((pv) >> 8 & 0xff))
#define PV_X(pv)		((u8)((pv) & 0xff))

static int ctl_ch_read(struct aes42hat *hat, int ch, u8 off, u8 *buf, int n)
{
	return ctl_read(hat, CTL_CHANNEL(ch) + off, buf, n);
}

static int aes42hat_mode_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	unsigned long pv = kcontrol->private_value;
	u8 mode;
	int ret = ctl_ch_read(hat, PV_CH(pv), CTL_CH_MODE, &mode, 1);

	if (ret)
		return ret;
	if (PV_X(pv) == MODE_REMOTE3)
		uc->value.enumerated.item[0] = !!(mode & MODE_REMOTE3);
	else
		uc->value.integer.value[0] = !!(mode & PV_X(pv));
	return 0;
}

/* Set the mode bits in mask to bits; returns 1 if that changed them, else 0. */
static int ctl_mode_update(struct aes42hat *hat, int ch, u8 mask, u8 bits)
{
	u8 mode, val;
	int ret;

	mutex_lock(&hat->lock);
	ret = ctl_ch_read(hat, ch, CTL_CH_MODE, &mode, 1);
	if (ret)
		goto out;
	val = (mode & ~mask) | bits;
	if (val == mode)
		goto out;	/* ret = 0: unchanged */
	ret = i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(ch) + CTL_CH_MODE, val);
	if (!ret)
		ret = 1;
out:
	mutex_unlock(&hat->lock);
	return ret;
}

static int aes42hat_mode_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	unsigned long pv = kcontrol->private_value;
	u8 bit = PV_X(pv);
	bool on = bit == MODE_REMOTE3 ? uc->value.enumerated.item[0] : uc->value.integer.value[0];

	return ctl_mode_update(kctl_hat(kcontrol), PV_CH(pv), bit, on ? bit : 0);
}

/*
 * "AES x Phantom Restore Switch": whether alsactl may switch phantom power on.
 * It restores the saved controls whenever the card registers (udev rule, and
 * at boot also alsa-restore.service), but the input may meanwhile be connected
 * to an AES3 output that doesn't tolerate phantom power. ALSA doesn't tell a
 * restore from any other write, hence the look at the name of the process.
 * alsactl restores in the order of registration, so this control has to come
 * before "AES x Phantom Power Switch".
 */
static int aes42hat_phrestore_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.integer.value[0] =
		READ_ONCE(kctl_hat(kcontrol)->ph_restore[PV_CH(kcontrol->private_value)]);
	return 0;
}

static int aes42hat_phrestore_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value);
	bool on = uc->value.integer.value[0], changed;

	mutex_lock(&hat->lock);
	changed = hat->ph_restore[ch] != on;
	WRITE_ONCE(hat->ph_restore[ch], on);
	mutex_unlock(&hat->lock);
	return changed;
}

static int aes42hat_phantom_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value);

	if (uc->value.integer.value[0] && !READ_ONCE(hat->ph_restore[ch]) &&
	    !strcmp(current->comm, "alsactl")) {
		dev_info(&hat->ctl->dev, "AES %c: saved phantom power not switched on\n", 'A' + ch);
		return 0;
	}
	return aes42hat_mode_put(kcontrol, uc);
}

/* "AES x Transmit Source": the external loopback, in the order of the EXTLOOP field */
static const char * const aes42hat_txsrc_texts[] = {
	"Playback", "SRC Output", "Receiver Output", "Line Input",
};

static int aes42hat_txsrc_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	return snd_ctl_enum_info(uinfo, 1, ARRAY_SIZE(aes42hat_txsrc_texts), aes42hat_txsrc_texts);
}

static int aes42hat_txsrc_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	u8 mode;
	int ret = ctl_ch_read(kctl_hat(kcontrol), PV_CH(kcontrol->private_value), CTL_CH_MODE, &mode, 1);

	if (ret)
		return ret;
	uc->value.enumerated.item[0] = (mode & MODE_EXTLOOP) >> MODE_EXTLOOP_SHIFT;
	return 0;
}

static int aes42hat_txsrc_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	unsigned int item = uc->value.enumerated.item[0];

	if (item >= ARRAY_SIZE(aes42hat_txsrc_texts))
		return -EINVAL;
	return ctl_mode_update(kctl_hat(kcontrol), PV_CH(kcontrol->private_value),
			       MODE_EXTLOOP, item << MODE_EXTLOOP_SHIFT);
}

static const char * const aes42hat_remote_texts[] = { "Mode 2", "Mode 3" };

static int aes42hat_remote_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	return snd_ctl_enum_info(uinfo, 1, ARRAY_SIZE(aes42hat_remote_texts), aes42hat_remote_texts);
}

/* A signal with errors is one, too: its phase is invalid, though */
static int channel_signal(struct aes42hat *hat, int ch)
{
	int ret = ctl_channel_receiving(hat, ch);

	return ret ? ret : READ_ONCE(hat->rx[ch].faulty);
}

static int aes42hat_signal_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	int ret = channel_signal(kctl_hat(kcontrol), PV_CH(kcontrol->private_value));

	if (ret < 0)
		return ret;
	uc->value.integer.value[0] = ret;
	return 0;
}

static int aes42hat_dev_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = -32768;	/* -32768: no signal */
	uinfo->value.integer.max = 32767;
	return 0;
}

static int aes42hat_dev_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	u8 buf[2];
	int ret = ctl_ch_read(kctl_hat(kcontrol), PV_CH(kcontrol->private_value), CTL_CH_FREQ, buf, 2);

	if (ret)
		return ret;
	uc->value.integer.value[0] = (s16)(buf[0] | buf[1] << 8);
	return 0;
}

static int aes42hat_vphantom_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 255;
	return 0;
}

static int aes42hat_vphantom_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	u8 v;
	int ret = ctl_ch_read(kctl_hat(kcontrol), PV_CH(kcontrol->private_value), CTL_CH_VPHANTOM, &v, 1);

	if (ret)
		return ret;
	uc->value.integer.value[0] = v;
	return 0;
}

/*
 * Channel status through the controller's image of the SRC4392 buffers:
 * page 1 receive, page 2 transmit, 0x00..0x2F, the left subchannel at even
 * and the right at odd addresses, each byte bit-reversed (data sheet,
 * tables 5..8). ALSA's IEC958 status has the first transmitted bit in bit 0.
 */
/*
 * Page selection, access and return to page 0 (control registers) go into one
 * I2C transfer with repeated starts: tools use the same page register.
 */
/* One buffer of page 1 or 2: 48 bytes from 0x00 (channel status) or 0x40 (user data). */
static int src_buf_read(struct aes42hat *hat, int ch, u8 page, u8 reg, u8 *buf)
{
	u8 sel[2] = { SRC_PAGE, page }, page0[2] = { SRC_PAGE, 0 };
	u8 start = SRC_INC | reg;
	struct i2c_msg m[] = {
		{ .addr = SRC_ADDR(ch), .len = sizeof(sel), .buf = sel },
		{ .addr = SRC_ADDR(ch), .len = 1, .buf = &start },
		{ .addr = SRC_ADDR(ch), .flags = I2C_M_RD, .len = 48, .buf = buf },
		{ .addr = SRC_ADDR(ch), .len = sizeof(page0), .buf = page0 },
	};
	int ret = i2c_transfer(hat->ctl->adapter, m, ARRAY_SIZE(m));

	if (ret < 0)
		return ret;
	return ret == ARRAY_SIZE(m) ? 0 : -EIO;
}

/* Channel status of one subchannel (0 left, 1 right) of page 1 or 2. */
static int src_cs_read(struct aes42hat *hat, int ch, u8 page, int sub, u8 *status)
{
	u8 buf[48];
	int ret, i;

	ret = src_buf_read(hat, ch, page, 0x00, buf);
	if (ret)
		return ret;
	for (i = 0; i < 24; i++)
		status[i] = bitrev8(buf[2 * i + sub]);
	return 0;
}

/* Transmit channel status, left and right subchannel. */
static int src_cs_write(struct aes42hat *hat, int ch, const u8 *left, const u8 *right)
{
	u8 sel[2] = { SRC_PAGE, 2 }, page0[2] = { SRC_PAGE, 0 }, buf[1 + 48];
	struct i2c_msg m[] = {
		{ .addr = SRC_ADDR(ch), .len = sizeof(sel), .buf = sel },
		{ .addr = SRC_ADDR(ch), .len = sizeof(buf), .buf = buf },
		{ .addr = SRC_ADDR(ch), .len = sizeof(page0), .buf = page0 },
	};
	int ret, i;

	buf[0] = SRC_INC | 0x00;
	for (i = 0; i < 24; i++) {
		buf[1 + 2 * i] = bitrev8(left[i]);
		buf[2 + 2 * i] = bitrev8(right[i]);
	}
	ret = i2c_transfer(hat->ctl->adapter, m, ARRAY_SIZE(m));
	if (ret < 0)
		return ret;
	return ret == ARRAY_SIZE(m) ? 0 : -EIO;
}

/* AES3-2 byte 4 bits 3..6: sampling frequency (byte 4 of ALSA's status) */
#define AES4_PRO_FS		(15 << 3)
#define AES4_PRO_FS_96000	(2 << 3)
#define AES4_PRO_FS_192000	(3 << 3)
#define AES4_PRO_FS_88200	(10 << 3)
#define AES4_PRO_FS_176400	(11 << 3)
#define AES4_PRO_FS_SCALING	(1 << 7)	/* 1/1.001 */

/*
 * AES3-2 byte 2: bits 0..2 = 0 is a maximum of 20 bits, 4 of 24 bits
 * (IEC958_AES2_PRO_SBITS_20 = 2 would be 20 bits plus coordination signal);
 * bits 3..5 = 5 is 24 of 24 or 20 of 20 bits, 1 is 20 of 24 or 16 of 20
 * (asoundef.h's IEC958_AES2_PRO_WORDLEN_20_16 = 6 is 21 or 17 bits in
 * AES3-2-2009).
 */
#define AES2_PRO_SBITS_MAX20	(0 << 0)
#define AES2_PRO_WORDLEN_20_16	(1 << 3)

/* Professional baseline: no emphasis, two-channel mode, 24 bits. */
static void cs_baseline(u8 *cs)
{
	memset(cs, 0, 24);
	cs[0] = IEC958_AES0_PROFESSIONAL | IEC958_AES0_PRO_EMPHASIS_NONE;
	cs[1] = IEC958_AES1_PRO_MODE_TWO;
	cs[2] = IEC958_AES2_PRO_SBITS_24 | IEC958_AES2_PRO_WORDLEN_24_20;
}

/*
 * Enter the fields the driver keeps: the sampling frequency, and in
 * professional format the word length (width 0: left as it is). Rates
 * without a code (64, 128 kHz professional) are "not indicated".
 */
static void cs_fill(u8 *cs, unsigned int rate, unsigned int width)
{
	u8 fs0 = IEC958_AES0_PRO_FS_NOTID, fs4 = 0, con;

	if (!(cs[0] & IEC958_AES0_PROFESSIONAL)) {
		switch (rate) {
		case 32000: con = IEC958_AES3_CON_FS_32000; break;
		case 44100: con = IEC958_AES3_CON_FS_44100; break;
		case 48000: con = IEC958_AES3_CON_FS_48000; break;
		case 88200: con = IEC958_AES3_CON_FS_88200; break;
		case 96000: con = IEC958_AES3_CON_FS_96000; break;
		case 128000: con = IEC958_AES3_CON_FS_128000; break;
		case 176400: con = IEC958_AES3_CON_FS_176400; break;
		case 192000: con = IEC958_AES3_CON_FS_192000; break;
		default: con = IEC958_AES3_CON_FS_NOTID; break;
		}
		cs[3] = (cs[3] & ~IEC958_AES3_CON_FS) | con;
		return;
	}
	switch (rate) {
	case 32000: fs0 = IEC958_AES0_PRO_FS_32000; break;
	case 44100: fs0 = IEC958_AES0_PRO_FS_44100; break;
	case 48000: fs0 = IEC958_AES0_PRO_FS_48000; break;
	case 88200: fs4 = AES4_PRO_FS_88200; break;
	case 96000: fs4 = AES4_PRO_FS_96000; break;
	case 176400: fs4 = AES4_PRO_FS_176400; break;
	case 192000: fs4 = AES4_PRO_FS_192000; break;
	}
	cs[0] = (cs[0] & ~IEC958_AES0_PRO_FS) | fs0;
	cs[4] = (cs[4] & ~(AES4_PRO_FS | AES4_PRO_FS_SCALING)) | fs4;
	if (!width)
		return;
	cs[2] &= ~(IEC958_AES2_PRO_SBITS | IEC958_AES2_PRO_WORDLEN);
	if (width <= 16)
		cs[2] |= AES2_PRO_SBITS_MAX20 | AES2_PRO_WORDLEN_20_16;
	else if (width <= 20)
		cs[2] |= AES2_PRO_SBITS_MAX20 | IEC958_AES2_PRO_WORDLEN_24_20;
	else
		cs[2] |= IEC958_AES2_PRO_SBITS_24 | IEC958_AES2_PRO_WORDLEN_24_20;
}

/*
 * Bring the transmitted channel status of all channels up to date with the
 * rate and width in effect, writing only what changed. Called with
 * hat->lock held (or before the component exists).
 */
static void aes42hat_cs_sync(struct aes42hat *hat)
{
	int ch, ret;

	for (ch = 0; ch < AES42HAT_CHANNELS; ch++) {
		u8 (*cs)[24] = hat->tx_cs[ch];

		if (hat->tx_link[ch])
			memcpy(cs[1], cs[0], 24);
		cs_fill(cs[0], hat->rate, hat->tx_width);
		cs_fill(cs[1], hat->rate, hat->tx_width);
		if (hat->tx_valid[ch] && !memcmp(cs, hat->tx_sent[ch], sizeof(hat->tx_sent[ch])))
			continue;
		ret = src_cs_write(hat, ch, cs[0], cs[1]);
		if (ret) {
			dev_warn(&hat->ctl->dev, "channel %c: channel status not written: %d\n",
				 'A' + ch, ret);
			hat->tx_valid[ch] = false;
			continue;
		}
		memcpy(hat->tx_sent[ch], cs, sizeof(hat->tx_sent[ch]));
		hat->tx_valid[ch] = true;
	}
}

/* At unbind: zero, as the controller leaves it without a driver. */
static void aes42hat_cs_clear_action(void *data)
{
	struct aes42hat *hat = data;
	u8 zero[24] = { 0 };
	int ch;

	for (ch = 0; ch < AES42HAT_CHANNELS; ch++)
		src_cs_write(hat, ch, zero, zero);
}

static int aes42hat_iec958_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_IEC958;
	uinfo->count = 1;
	return 0;
}

static int aes42hat_iec958_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	unsigned long pv = kcontrol->private_value;
	int ret;

	mutex_lock(&hat->lock);
	ret = src_cs_read(hat, PV_CH(pv), PV_X(pv) & 0x0f, PV_X(pv) >> 4, uc->value.iec958.status);
	mutex_unlock(&hat->lock);
	return ret;
}

#define CS_RIGHT		0x10	/* private value: right subchannel */

/* The right playback channel status changed by other means than its put. */
static void notify_tx_right(struct aes42hat *hat, int ch)
{
	if (hat->card && hat->kc_tx_right[ch])
		snd_ctl_notify(hat->card, SNDRV_CTL_EVENT_MASK_VALUE, &hat->kc_tx_right[ch]->id);
}

/*
 * Playback, "IEC958 Playback Default" (left subchannel, both while linked)
 * and "IEC958 Right Playback Default" (right subchannel): the driver's
 * fields (sampling frequency, word length) stay as the driver keeps them,
 * the rest is taken over. Byte 23 is the controller's (CRCC) and doesn't
 * count as a change. While the subchannels are linked, the right one only
 * accepts its value as it is (alsactl restore), anything else is -EPERM.
 */
static int aes42hat_iec958_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value);
	int sub = PV_X(kcontrol->private_value) & CS_RIGHT ? 1 : 0;
	u8 cs[24], *cur = hat->tx_cs[ch][sub];
	int changed;

	memcpy(cs, uc->value.iec958.status, sizeof(cs));
	mutex_lock(&hat->lock);
	cs_fill(cs, hat->rate, hat->tx_width);
	cs[23] = cur[23];
	changed = memcmp(cs, cur, sizeof(cs)) != 0;
	if (sub && hat->tx_link[ch] && changed) {
		mutex_unlock(&hat->lock);
		return -EPERM;
	}
	memcpy(cur, cs, sizeof(cs));
	aes42hat_cs_sync(hat);
	mutex_unlock(&hat->lock);
	if (changed && !sub && hat->tx_link[ch])
		notify_tx_right(hat, ch);
	return hat->tx_valid[ch] ? changed : -EIO;
}

/* "IEC958 Subchannel Link Playback Switch": both subchannels alike. */
static int aes42hat_link_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);

	uc->value.integer.value[0] = hat->tx_link[PV_CH(kcontrol->private_value)];
	return 0;
}

static int aes42hat_link_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value);
	bool link = uc->value.integer.value[0], right_changed;

	mutex_lock(&hat->lock);
	if (link == hat->tx_link[ch]) {
		mutex_unlock(&hat->lock);
		return 0;
	}
	/* unlinking starts the right subchannel from the left one */
	right_changed = link && memcmp(hat->tx_cs[ch][1], hat->tx_cs[ch][0], 24);
	hat->tx_link[ch] = link;
	aes42hat_cs_sync(hat);
	mutex_unlock(&hat->lock);
	if (right_changed)
		notify_tx_right(hat, ch);
	return 1;
}

/*
 * "AES x User Data": user bits of the latest block received, 24 bytes of the
 * left subchannel followed by 24 of the right one, first transmitted bit in
 * bit 0. AES42 microphones send their status there, in several pages.
 */
static int aes42hat_userdata_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_BYTES;
	uinfo->count = 48;
	return 0;
}

static int aes42hat_userdata_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	u8 buf[48];
	int ret, i;

	mutex_lock(&hat->lock);
	ret = src_buf_read(hat, PV_CH(kcontrol->private_value), 1, 0x40, buf);
	mutex_unlock(&hat->lock);
	if (ret)
		return ret;
	for (i = 0; i < 24; i++) {
		uc->value.bytes.data[i] = bitrev8(buf[2 * i]);
		uc->value.bytes.data[24 + i] = bitrev8(buf[2 * i + 1]);
	}
	return 0;
}

/*
 * "AES x Remote Command": up to 4 AES42 remote commands, pairs of command and
 * data byte (AES42 annex A), sent once in this order; unused pairs are 0xff
 * 0xff. Write-only, so that alsactl doesn't save and repeat them. Needs
 * phantom power and remote mode 2.
 *
 * A write to the controller's buffer replaces commands not sent yet, so a put
 * first waits until the previous ones are out: 24 bit periods of 1.33 ms each,
 * twice that as a synchronization word may come before each of them.
 */
#define REMOTE_ADDR		0x76	/* the controller's remote command buffers */
#define REMOTE_BUF		64	/* bytes per channel */
#define REMOTE_BYTES		8
#define REMOTE_CMD_MS		65

static int aes42hat_remotecmd_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_BYTES;
	uinfo->count = REMOTE_BYTES;
	return 0;
}

static int aes42hat_remotecmd_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value);
	u8 buf[1 + REMOTE_BUF], mode;
	struct i2c_msg m = { .addr = REMOTE_ADDR, .len = sizeof(buf), .buf = buf };
	int ret, i, n = 0;

	/* the whole buffer in one transfer: one pass sends exactly these */
	memset(buf, 0xff, sizeof(buf));
	buf[0] = ch * REMOTE_BUF;
	memcpy(buf + 1, uc->value.bytes.data, REMOTE_BYTES);
	for (i = 1; i <= REMOTE_BYTES; i += 2)
		n += buf[i] != 0xff || buf[i + 1] != 0xff;

	/* puts are serialized by the ALSA core, so remote_done needs no lock */
	if (time_before(jiffies, hat->remote_done[ch]))
		msleep(jiffies_to_msecs(hat->remote_done[ch] - jiffies));
	mutex_lock(&hat->lock);
	ret = ctl_ch_read(hat, ch, CTL_CH_MODE, &mode, 1);
	if (!ret && (mode & (MODE_PHANTOM | MODE_REMOTE3)) != MODE_PHANTOM)
		ret = -ENOLINK;		/* the controller would drop them */
	if (!ret) {
		ret = i2c_transfer(hat->ctl->adapter, &m, 1);
		ret = ret < 0 ? ret : ret == 1 ? 1 : -EIO;
		hat->remote_done[ch] = jiffies + msecs_to_jiffies(n * REMOTE_CMD_MS);
	}
	mutex_unlock(&hat->lock);
	return ret;
}

/*
 * "IEC958 Playback Con Mask" / "Pro Mask": the bits of the transmitted
 * channel status that "IEC958 Playback Default" sets. All bytes reach the
 * transmitter; not settable are the fields the driver keeps (sampling
 * frequency, in professional format also the word length) and, in
 * professional format, the CRCC that the controller enters.
 */
static int aes42hat_iec958_mask_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	u8 *m = uc->value.iec958.status;

	memset(m, 0xff, 24);
	if (PV_X(kcontrol->private_value)) {		/* professional */
		m[0] &= ~IEC958_AES0_PRO_FS;
		m[2] &= ~(IEC958_AES2_PRO_SBITS | IEC958_AES2_PRO_WORDLEN);
		m[4] &= ~(AES4_PRO_FS | AES4_PRO_FS_SCALING);
		m[23] = 0;
	} else {
		m[3] &= ~IEC958_AES3_CON_FS;
	}
	return 0;
}

#define RO_VOLATILE	(SNDRV_CTL_ELEM_ACCESS_READ | SNDRV_CTL_ELEM_ACCESS_VOLATILE)

#define AES42HAT_CHANNEL_CONTROLS(ch, letter)						\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Phantom Restore Switch",	\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_phrestore_get,		\
	  .put = aes42hat_phrestore_put, .private_value = CH_PV(ch, 0) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Phantom Power Switch",	\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_mode_get,			\
	  .put = aes42hat_phantom_put, .private_value = CH_PV(ch, MODE_PHANTOM) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Remote Mode",	\
	  .info = aes42hat_remote_info, .get = aes42hat_mode_get,			\
	  .put = aes42hat_mode_put, .private_value = CH_PV(ch, MODE_REMOTE3) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Mic Sync Switch",	\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_mode_get,			\
	  .put = aes42hat_mode_put, .private_value = CH_PV(ch, MODE_SYNC) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Signal",		\
	  .access = RO_VOLATILE, .info = snd_ctl_boolean_mono_info,			\
	  .get = aes42hat_signal_get, .private_value = CH_PV(ch, 0) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Deviation",	\
	  .access = RO_VOLATILE, .info = aes42hat_dev_info,				\
	  .get = aes42hat_dev_get, .private_value = CH_PV(ch, 0) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Phantom Voltage",	\
	  .access = RO_VOLATILE, .info = aes42hat_vphantom_info,			\
	  .get = aes42hat_vphantom_get, .private_value = CH_PV(ch, 0) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " User Data",	\
	  .access = RO_VOLATILE, .info = aes42hat_userdata_info,			\
	  .get = aes42hat_userdata_get, .private_value = CH_PV(ch, 0) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Remote Command",	\
	  .access = SNDRV_CTL_ELEM_ACCESS_WRITE, .info = aes42hat_remotecmd_info,	\
	  .put = aes42hat_remotecmd_put, .private_value = CH_PV(ch, 0) }

#define AES42HAT_LOOPBACK_CONTROLS(ch, letter)						\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Transmit Source",	\
	  .info = aes42hat_txsrc_info, .get = aes42hat_txsrc_get,			\
	  .put = aes42hat_txsrc_put, .private_value = CH_PV(ch, 0) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Internal Loopback Switch",	\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_mode_get,			\
	  .put = aes42hat_mode_put, .private_value = CH_PV(ch, MODE_INTLOOP) }

/* IEC958 controls with index = channel; ASoC would reset the index to 0. */
/*
 * Per channel: received channel status of the left and right subchannel,
 * the subchannel link (before the right playback control, so that alsactl
 * restores it first), transmitted channel status left (both while linked)
 * and right, masks.
 */
#define AES42HAT_IEC958_CONTROLS(ch)							\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = SNDRV_CTL_NAME_IEC958("", CAPTURE, DEFAULT), .index = ch,		\
	  .access = RO_VOLATILE, .info = aes42hat_iec958_info,				\
	  .get = aes42hat_iec958_get, .private_value = CH_PV(ch, 1) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = SNDRV_CTL_NAME_IEC958("Right ", CAPTURE, DEFAULT), .index = ch,		\
	  .access = RO_VOLATILE, .info = aes42hat_iec958_info,				\
	  .get = aes42hat_iec958_get, .private_value = CH_PV(ch, 1 | CS_RIGHT) },	\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = SNDRV_CTL_NAME_IEC958("Subchannel Link ", PLAYBACK, SWITCH), .index = ch,	\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_link_get,			\
	  .put = aes42hat_link_put, .private_value = CH_PV(ch, 0) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = SNDRV_CTL_NAME_IEC958("", PLAYBACK, DEFAULT), .index = ch,		\
	  .info = aes42hat_iec958_info, .get = aes42hat_iec958_get,			\
	  .put = aes42hat_iec958_put, .private_value = CH_PV(ch, 2) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = SNDRV_CTL_NAME_IEC958("Right ", PLAYBACK, DEFAULT), .index = ch,	\
	  .info = aes42hat_iec958_info, .get = aes42hat_iec958_get,			\
	  .put = aes42hat_iec958_put, .private_value = CH_PV(ch, 2 | CS_RIGHT) },	\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = SNDRV_CTL_NAME_IEC958("", PLAYBACK, CON_MASK), .index = ch,		\
	  .access = SNDRV_CTL_ELEM_ACCESS_READ, .info = aes42hat_iec958_info,		\
	  .get = aes42hat_iec958_mask_get, .private_value = CH_PV(ch, 0) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = SNDRV_CTL_NAME_IEC958("", PLAYBACK, PRO_MASK), .index = ch,		\
	  .access = SNDRV_CTL_ELEM_ACCESS_READ, .info = aes42hat_iec958_info,		\
	  .get = aes42hat_iec958_mask_get, .private_value = CH_PV(ch, 1) }

static const struct snd_kcontrol_new aes42hat_iec958_controls[] = {
	AES42HAT_IEC958_CONTROLS(0),
	AES42HAT_IEC958_CONTROLS(1),
	AES42HAT_IEC958_CONTROLS(2),
	AES42HAT_IEC958_CONTROLS(3),
};

/* --- receive path: SRC bypass ------------------------------------------- */

/*
 * True if the channel's input has the sampling rate in effect; dev is its
 * deviation from the phase meter. The phase alone doesn't tell: it is also
 * steady when the rates are in a simple ratio. The deviation is then at its
 * limit or invalid, except at half the rate: the controller takes every other
 * block for missed and measures 0 ppm. The receiver's own estimate of the
 * rate range (RXCKR) covers that case. Returns a negative error if it can't
 * be read.
 */
static int aes42hat_rx_same_rate(struct aes42hat *hat, int ch, s16 dev)
{
	int mult;

	if (dev == S16_MIN || abs(dev) == S16_MAX)
		return 0;
	mult = src_rxckr_mult(hat, ch);
	if (mult == -EAGAIN)
		return 0;	/* not determined */
	return mult < 0 ? mult : mult == rate_mult(hat->rate);
}

/* Whether the capture path chosen bypasses the SRC at the moment */
static bool aes42hat_want_bypass(const struct aes42hat_rx *r)
{
	return r->path == PATH_TRANSPARENT || (r->path == PATH_AUTO && r->freq_lock);
}

/*
 * Evaluate a new measurement window of a channel (hat->lock held). Returns a
 * mask of the controls to notify: 1 frequency lock, 2 bypass.
 */
static int aes42hat_rx_eval(struct aes42hat *hat, int ch)
{
	struct aes42hat_rx *r = &hat->rx[ch];
	bool lock = r->freq_lock, want, valid;
	const char *why = NULL;
	u8 buf[6], path;	/* phase and deviation, latched together */
	int notify = 0, ret;
	s32 step = 0;
	u32 phase;
	s16 frac;

	ret = ctl_ch_read(hat, ch, CTL_CH_PHASE, buf, sizeof(buf));
	if (!ret)
		ret = ctl_ch_read(hat, ch, CTL_CH_RXPATH, &path, 1);
	if (ret)
		return 0;
	phase = get_unaligned_le32(buf);
	frac = (s16)(phase & 0xffff);	/* phase within the frame, 0 = aligned */
	valid = phase != 0x80000000 && (path & RXPATH_RXLOCK);
	if (valid && r->prev_valid) {
		step = (s32)phase - r->prev_phase;
		if (step >= AES42HAT_PHASE_WRAP / 2)
			step -= AES42HAT_PHASE_WRAP;
		else if (step < -AES42HAT_PHASE_WRAP / 2)
			step += AES42HAT_PHASE_WRAP;
	}
	/*
	 * Acquiring needs a settled phase. Once locked, the source may follow
	 * disturbances of the local clock (e.g. PTP servo under load), which
	 * do no harm while the phase stays away from the slip zone.
	 */
	if (!valid)
		why = "no receiver lock";
	else if (!r->prev_valid)
		why = "no previous phase";
	else if (abs(frac) > AES42HAT_FLOCK_RANGE)
		why = "phase out of range";
	else if (abs(step) > (lock ? AES42HAT_FLOCK_HOLD : AES42HAT_FLOCK_STEP))
		why = "phase step";
	if (!why) {
		ret = aes42hat_rx_same_rate(hat, ch, (s16)get_unaligned_le16(&buf[4]));
		if (ret < 0)
			return 0;
		if (!ret)
			why = "other sampling rate";
	}
	if (why)
		r->good = 0;
	else if (r->good < AES42HAT_FLOCK_WINDOWS)
		r->good++;
	r->prev_phase = (s32)phase;
	r->prev_valid = valid;
	r->prev_dev = (s16)get_unaligned_le16(&buf[4]);
	r->freq_lock = r->good >= AES42HAT_FLOCK_WINDOWS;
	if (r->freq_lock != lock)
		notify |= 1;
	if (lock && !r->freq_lock) {
		if (valid)
			dev_info_ratelimited(&hat->ctl->dev,
					     "AES %c: frequency lock lost: %s (phase %d, step %d, 1/1000 frame)\n",
					     'A' + ch, why, frac * 1000 / 65536, step * 1000 / 65536);
		else
			dev_info_ratelimited(&hat->ctl->dev, "AES %c: frequency lock lost: %s\n",
					     'A' + ch, why);
	}

	want = aes42hat_want_bypass(r);
	/* also corrects the controller's state, e.g. after it was reset */
	if (want != r->bypass || want != !!(path & RXPATH_BYPASS)) {
		ret = i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(ch) + CTL_CH_RXPATH,
						want ? RXPATH_BYPASS : 0);
		if (!ret && want != r->bypass) {
			r->bypass = want;
			notify |= 2;
		}
	}
	return notify;
}

/*
 * Add up the receive errors of a channel (hat->lock held); called for every
 * measurement window, before the controller's counts can wrap. Returns 4 if
 * there are new ones, to notify their control, plus 8 if the automatic mute
 * has changed, which is read along with them.
 */
static int aes42hat_rx_errors(struct aes42hat *hat, int ch)
{
	struct aes42hat_rx *r = &hat->rx[ch];
	u8 cnt[RXERR_COUNT + 2], n[RXERR_COUNT] = { 0 };	/* 0x26..0x2C */
	int i, any = 0, notify = 0;

	if (!hat->has_rxerr || ctl_ch_read(hat, ch, CTL_CH_RXERR, cnt, sizeof(cnt)))
		return 0;
	for (i = 0; r->err_seen && i < RXERR_COUNT; i++) {
		n[i] = cnt[i] - r->err_prev[i];
		r->err[i] += n[i];
		any |= n[i];
	}
	memcpy(r->err_prev, cnt, sizeof(r->err_prev));
	r->err_seen = true;
	WRITE_ONCE(r->faulty, n[RXERR_PARITY] + n[RXERR_CODING] >= RXERR_FAULTY);
	if (hat->has_automute) {
		/* also corrects the controller's state, e.g. after it was reset */
		if (cnt[CTL_CH_AUTOMUTE - CTL_CH_RXERR] != r->automute)
			i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(ch) + CTL_CH_AUTOMUTE, r->automute);
		if (cnt[CTL_CH_AUTOMUTED - CTL_CH_RXERR] != r->muted) {
			WRITE_ONCE(r->muted, cnt[CTL_CH_AUTOMUTED - CTL_CH_RXERR]);
			notify = 8;
		}
	}
	return (any ? 4 : 0) | notify;
}

/* MCLK from the host for an AES source: the servo has to steer it */
static bool aes42hat_steered(const struct aes42hat *hat)
{
	return hat->mclk_on && !source_sets_rate(hat->source);
}

static void aes42hat_rx_work(struct work_struct *work)
{
	struct aes42hat *hat = container_of(to_delayed_work(work), struct aes42hat, rx_work);
	int notify[AES42HAT_CHANNELS] = { 0 }, ch;
	bool window = false, steered;
	u8 count;

	mutex_lock(&hat->lock);
	/* the count is common to all channels: one byte per poll */
	if (!ctl_ch_read(hat, 0, CTL_CH_MEASCOUNT, &count, 1) &&
	    (!hat->meas_seen || count != hat->meas_count)) {
		hat->meas_count = count;
		hat->meas_seen = true;
		window = true;
		hat->windows++;
		for (ch = 0; ch < AES42HAT_CHANNELS; ch++)
			notify[ch] = aes42hat_rx_eval(hat, ch) | aes42hat_rx_errors(hat, ch);
	}
	aes42hat_watch_source(hat, window);
	steered = aes42hat_steered(hat);
	mutex_unlock(&hat->lock);
	if (window && steered)
		sysfs_notify(&hat->ctl->dev.kobj, NULL, "servo");

	for (ch = 0; ch < AES42HAT_CHANNELS; ch++) {
		if (notify[ch] & 1)
			snd_ctl_notify(hat->card, SNDRV_CTL_EVENT_MASK_VALUE, &hat->rx[ch].kc_lock->id);
		if (notify[ch] & 2)
			snd_ctl_notify(hat->card, SNDRV_CTL_EVENT_MASK_VALUE, &hat->rx[ch].kc_bypass->id);
		if (notify[ch] & 4)
			snd_ctl_notify(hat->card, SNDRV_CTL_EVENT_MASK_VALUE, &hat->rx[ch].kc_err->id);
		if (notify[ch] & 8)
			snd_ctl_notify(hat->card, SNDRV_CTL_EVENT_MASK_VALUE, &hat->rx[ch].kc_muted->id);
	}
	schedule_delayed_work(&hat->rx_work, msecs_to_jiffies(AES42HAT_RX_POLL_MS));
}

/*
 * Write a channel's SRC processing to the controller (hat->lock held):
 * neutral unless the capture path is SRC.
 */
static int srcset_apply(struct aes42hat *hat, int ch)
{
	static const u8 dem[] = { 0, SRCSET_AUTODEM, 3 << SRCSET_DEM_SHIFT, 2 << SRCSET_DEM_SHIFT,
				  1 << SRCSET_DEM_SHIFT };	/* as aes42hat_deemph_texts */
	const struct aes42hat_srcset *s = &hat->srcset[ch];
	u8 buf[4] = { 0 };

	if (!hat->has_src)
		return 0;
	if (hat->rx[ch].path == PATH_SRC) {
		buf[0] = dem[s->deemph] | s->delay;
		buf[1] = s->wordlen | (s->mute ? SRCSET_MUTE : 0);
		buf[2] = AES42HAT_VOL_MAX - s->vol[0];
		buf[3] = AES42HAT_VOL_MAX - s->vol[1];
	}
	return i2c_smbus_write_i2c_block_data(hat->ctl, CTL_CHANNEL(ch) + CTL_CH_SRC, sizeof(buf), buf);
}

static const char * const aes42hat_path_texts[] = { "SRC", "Auto", "Transparent" };

static int aes42hat_path_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	return snd_ctl_enum_info(uinfo, 1, ARRAY_SIZE(aes42hat_path_texts), aes42hat_path_texts);
}

static int aes42hat_path_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.enumerated.item[0] = kctl_hat(kcontrol)->rx[PV_CH(kcontrol->private_value)].path;
	return 0;
}

static int aes42hat_path_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value), ret = 0;
	struct aes42hat_rx *r = &hat->rx[ch];
	unsigned int path = uc->value.enumerated.item[0];
	bool want, notify = false;

	if (path >= ARRAY_SIZE(aes42hat_path_texts))
		return -EINVAL;
	mutex_lock(&hat->lock);
	if (path != r->path) {
		r->path = path;
		ret = 1;
		/* at once; if it fails, the next window tries again */
		want = aes42hat_want_bypass(r);
		if (want != r->bypass &&
		    !i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(ch) + CTL_CH_RXPATH,
					       want ? RXPATH_BYPASS : 0)) {
			r->bypass = want;
			notify = true;
		}
		if (srcset_apply(hat, ch))
			dev_warn(&hat->ctl->dev, "AES %c: setting the SRC failed\n", 'A' + ch);
	}
	mutex_unlock(&hat->lock);
	if (notify)
		snd_ctl_notify(hat->card, SNDRV_CTL_EVENT_MASK_VALUE, &r->kc_bypass->id);
	return ret;
}

static int aes42hat_flock_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.integer.value[0] = kctl_hat(kcontrol)->rx[PV_CH(kcontrol->private_value)].freq_lock;
	return 0;
}

static int aes42hat_bypass_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.integer.value[0] = kctl_hat(kcontrol)->rx[PV_CH(kcontrol->private_value)].bypass;
	return 0;
}

/* Receive path controls (firmware 6): the read-only ones change by notification. */
#define AES42HAT_RXPATH_CONTROLS(ch, letter)						\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Capture Path",	\
	  .info = aes42hat_path_info, .get = aes42hat_path_get,				\
	  .put = aes42hat_path_put, .private_value = CH_PV(ch, 0) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Frequency Lock",	\
	  .access = SNDRV_CTL_ELEM_ACCESS_READ, .info = snd_ctl_boolean_mono_info,	\
	  .get = aes42hat_flock_get, .private_value = CH_PV(ch, 0) },			\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " SRC Bypass",	\
	  .access = SNDRV_CTL_ELEM_ACCESS_READ, .info = snd_ctl_boolean_mono_info,	\
	  .get = aes42hat_bypass_get, .private_value = CH_PV(ch, 0) }

static const struct snd_kcontrol_new aes42hat_rxpath_controls[] = {
	AES42HAT_RXPATH_CONTROLS(0, "A"),
	AES42HAT_RXPATH_CONTROLS(1, "B"),
	AES42HAT_RXPATH_CONTROLS(2, "C"),
	AES42HAT_RXPATH_CONTROLS(3, "D"),
};

/* "AES x Capture Switch" / "AES x Playback Switch": on = not muted */
static int aes42hat_mute_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	unsigned long pv = kcontrol->private_value;
	u8 mute;
	int ret = ctl_ch_read(kctl_hat(kcontrol), PV_CH(pv), CTL_CH_MUTE, &mute, 1);

	if (ret)
		return ret;
	uc->value.integer.value[0] = !(mute & PV_X(pv));
	return 0;
}

static int aes42hat_mute_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	unsigned long pv = kcontrol->private_value;
	u8 mute, val;
	int ret;

	mutex_lock(&hat->lock);
	ret = ctl_ch_read(hat, PV_CH(pv), CTL_CH_MUTE, &mute, 1);
	if (!ret) {
		val = uc->value.integer.value[0] ? mute & ~PV_X(pv) : mute | PV_X(pv);
		if (val != mute) {
			ret = i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(PV_CH(pv)) + CTL_CH_MUTE, val);
			if (!ret)
				ret = 1;
		}
	}
	mutex_unlock(&hat->lock);
	return ret;
}

#define AES42HAT_MUTE_CONTROLS(ch, letter)						\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Capture Switch",	\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_mute_get,			\
	  .put = aes42hat_mute_put, .private_value = CH_PV(ch, MUTE_IN) },		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Playback Switch",	\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_mute_get,			\
	  .put = aes42hat_mute_put, .private_value = CH_PV(ch, MUTE_OUT) }

static const struct snd_kcontrol_new aes42hat_mute_controls[] = {
	AES42HAT_MUTE_CONTROLS(0, "A"),
	AES42HAT_MUTE_CONTROLS(1, "B"),
	AES42HAT_MUTE_CONTROLS(2, "C"),
	AES42HAT_MUTE_CONTROLS(3, "D"),
};

/*
 * Take over new settings of a channel's SRC processing (hat->lock held).
 * Returns 1 if they differ, 0 if not, or an error, with the old ones kept.
 */
static int srcset_change(struct aes42hat *hat, int ch, const struct aes42hat_srcset *new)
{
	struct aes42hat_srcset old = hat->srcset[ch];
	int ret;

	if (!memcmp(&old, new, sizeof(old)))	/* only u8, no padding */
		return 0;
	hat->srcset[ch] = *new;
	ret = srcset_apply(hat, ch);
	if (ret)
		hat->srcset[ch] = old;
	return ret ? ret : 1;
}

static int aes42hat_volume_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 2;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = AES42HAT_VOL_MAX;
	return 0;
}

static int aes42hat_volume_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	const struct aes42hat_srcset *s = &kctl_hat(kcontrol)->srcset[PV_CH(kcontrol->private_value)];

	uc->value.integer.value[0] = s->vol[0];
	uc->value.integer.value[1] = s->vol[1];
	return 0;
}

static int aes42hat_volume_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value), ret;
	struct aes42hat_srcset s;
	long l = uc->value.integer.value[0], r = uc->value.integer.value[1];

	if (l < 0 || l > AES42HAT_VOL_MAX || r < 0 || r > AES42HAT_VOL_MAX)
		return -EINVAL;
	mutex_lock(&hat->lock);
	s = hat->srcset[ch];
	s.vol[0] = l;
	s.vol[1] = r;
	ret = srcset_change(hat, ch, &s);
	mutex_unlock(&hat->lock);
	return ret;
}

/* "AES x SRC Capture Switch": on = not muted */
static int aes42hat_softmute_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	uc->value.integer.value[0] = !kctl_hat(kcontrol)->srcset[PV_CH(kcontrol->private_value)].mute;
	return 0;
}

static int aes42hat_softmute_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value), ret;
	struct aes42hat_srcset s;

	mutex_lock(&hat->lock);
	s = hat->srcset[ch];
	s.mute = !uc->value.integer.value[0];
	ret = srcset_change(hat, ch, &s);
	mutex_unlock(&hat->lock);
	return ret;
}

static const char * const aes42hat_deemph_texts[] = {
	"Off", "Automatic", "32 kHz", "44.1 kHz", "48 kHz",
};
static const char * const aes42hat_wordlen_texts[] = { "24 bit", "20 bit", "18 bit", "16 bit" };
static const char * const aes42hat_delay_texts[] = {
	"64 samples", "32 samples", "16 samples", "8 samples",
};

enum { SRCSET_DEEMPH, SRCSET_WORDLEN, SRCSET_DELAY };

static const struct {
	const char * const *texts;
	unsigned int n;
} aes42hat_srcset_enums[] = {
	[SRCSET_DEEMPH] = { aes42hat_deemph_texts, ARRAY_SIZE(aes42hat_deemph_texts) },
	[SRCSET_WORDLEN] = { aes42hat_wordlen_texts, ARRAY_SIZE(aes42hat_wordlen_texts) },
	[SRCSET_DELAY] = { aes42hat_delay_texts, ARRAY_SIZE(aes42hat_delay_texts) },
};

static u8 *srcset_field(struct aes42hat_srcset *s, int kind)
{
	return kind == SRCSET_DEEMPH ? &s->deemph : kind == SRCSET_WORDLEN ? &s->wordlen : &s->delay;
}

static int aes42hat_srcset_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	int kind = PV_X(kcontrol->private_value);

	return snd_ctl_enum_info(uinfo, 1, aes42hat_srcset_enums[kind].n, aes42hat_srcset_enums[kind].texts);
}

static int aes42hat_srcset_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	unsigned long pv = kcontrol->private_value;

	uc->value.enumerated.item[0] = *srcset_field(&kctl_hat(kcontrol)->srcset[PV_CH(pv)], PV_X(pv));
	return 0;
}

static int aes42hat_srcset_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	unsigned long pv = kcontrol->private_value;
	unsigned int item = uc->value.enumerated.item[0];
	struct aes42hat_srcset s;
	int ret;

	if (item >= aes42hat_srcset_enums[PV_X(pv)].n)
		return -EINVAL;
	mutex_lock(&hat->lock);
	s = hat->srcset[PV_CH(pv)];
	*srcset_field(&s, PV_X(pv)) = item;
	ret = srcset_change(hat, PV_CH(pv), &s);
	mutex_unlock(&hat->lock);
	return ret;
}

static int aes42hat_inrate_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 32 * AES42HAT_RATE_MAX;
	return 0;
}

static int aes42hat_inrate_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	int ch = PV_CH(kcontrol->private_value), ret;
	u8 buf[2];

	ret = channel_signal(hat, ch);	/* else the ratio isn't updated */
	if (ret < 0)
		return ret;
	uc->value.integer.value[0] = 0;
	if (!ret)
		return 0;
	ret = src_reg_read(hat, ch, SRC_RATIO, buf, sizeof(buf));
	if (ret)
		return ret;
	uc->value.integer.value[0] = DIV_ROUND_CLOSEST_ULL((u64)get_unaligned_be16(buf) * hat->rate, 2048);
	return 0;
}

static const DECLARE_TLV_DB_SCALE(aes42hat_volume_tlv, -12750, 50, 0);

#define AES42HAT_SRCSET_ENUM(ch, letter, text, kind)					\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " " text,		\
	  .info = aes42hat_srcset_info, .get = aes42hat_srcset_get,			\
	  .put = aes42hat_srcset_put, .private_value = CH_PV(ch, kind) }

#define AES42HAT_SRC_CONTROLS(ch, letter)						\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " SRC Capture Volume", \
	  .access = SNDRV_CTL_ELEM_ACCESS_READWRITE | SNDRV_CTL_ELEM_ACCESS_TLV_READ,	\
	  .info = aes42hat_volume_info, .get = aes42hat_volume_get,			\
	  .put = aes42hat_volume_put, .tlv.p = aes42hat_volume_tlv,			\
	  .private_value = CH_PV(ch, 0) },						\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " SRC Capture Switch", \
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_softmute_get,		\
	  .put = aes42hat_softmute_put, .private_value = CH_PV(ch, 0) },		\
	AES42HAT_SRCSET_ENUM(ch, letter, "De-Emphasis", SRCSET_DEEMPH),			\
	AES42HAT_SRCSET_ENUM(ch, letter, "SRC Word Length", SRCSET_WORDLEN),		\
	AES42HAT_SRCSET_ENUM(ch, letter, "SRC Filter Delay", SRCSET_DELAY),		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " SRC Input Rate",	\
	  .access = RO_VOLATILE, .info = aes42hat_inrate_info,				\
	  .get = aes42hat_inrate_get, .private_value = CH_PV(ch, 0) }

static const struct snd_kcontrol_new aes42hat_src_controls[] = {
	AES42HAT_SRC_CONTROLS(0, "A"),
	AES42HAT_SRC_CONTROLS(1, "B"),
	AES42HAT_SRC_CONTROLS(2, "C"),
	AES42HAT_SRC_CONTROLS(3, "D"),
};

static int aes42hat_rxerr_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = RXERR_COUNT;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = INT_MAX;
	return 0;
}

static int aes42hat_rxerr_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	const struct aes42hat_rx *r = &kctl_hat(kcontrol)->rx[PV_CH(kcontrol->private_value)];
	int i;

	for (i = 0; i < RXERR_COUNT; i++)
		uc->value.integer.value[i] = READ_ONCE(r->err[i]) & INT_MAX;
	return 0;
}

#define AES42HAT_RXERR_CONTROL(ch, letter)						\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Receive Errors",	\
	  .access = SNDRV_CTL_ELEM_ACCESS_READ, .info = aes42hat_rxerr_info,		\
	  .get = aes42hat_rxerr_get, .private_value = CH_PV(ch, 0) }

static const struct snd_kcontrol_new aes42hat_rxerr_controls[] = {
	AES42HAT_RXERR_CONTROL(0, "A"),
	AES42HAT_RXERR_CONTROL(1, "B"),
	AES42HAT_RXERR_CONTROL(2, "C"),
	AES42HAT_RXERR_CONTROL(3, "D"),
};

/* "AES x Auto-Mute ... Switch": on = mute the received signal for that reason */
static int aes42hat_automute_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	unsigned long pv = kcontrol->private_value;

	uc->value.integer.value[0] = !!(kctl_hat(kcontrol)->rx[PV_CH(pv)].automute & PV_X(pv));
	return 0;
}

static int aes42hat_automute_put(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	struct aes42hat *hat = kctl_hat(kcontrol);
	unsigned long pv = kcontrol->private_value;
	struct aes42hat_rx *r = &hat->rx[PV_CH(pv)];
	int ret = 0;
	u8 val;

	mutex_lock(&hat->lock);
	val = uc->value.integer.value[0] ? r->automute | PV_X(pv) : r->automute & ~PV_X(pv);
	if (val != r->automute) {
		ret = i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(PV_CH(pv)) + CTL_CH_AUTOMUTE, val);
		if (!ret) {
			r->automute = val;
			ret = 1;
		}
	}
	mutex_unlock(&hat->lock);
	return ret;
}

/* "AES x Auto-Muted": no lock, non-audio, invalid samples, no channel status yet */
static int aes42hat_automuted_info(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_BOOLEAN;
	uinfo->count = AUTOMUTE_REASONS;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 1;
	return 0;
}

static int aes42hat_automuted_get(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *uc)
{
	u8 muted = READ_ONCE(kctl_hat(kcontrol)->rx[PV_CH(kcontrol->private_value)].muted);
	int i;

	for (i = 0; i < AUTOMUTE_REASONS; i++)
		uc->value.integer.value[i] = muted >> i & 1;
	return 0;
}

#define AES42HAT_AUTOMUTE_SWITCH(ch, letter, what, bit)					\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER,						\
	  .name = "AES " letter " Auto-Mute " what " Switch",				\
	  .info = snd_ctl_boolean_mono_info, .get = aes42hat_automute_get,		\
	  .put = aes42hat_automute_put, .private_value = CH_PV(ch, bit) }

#define AES42HAT_AUTOMUTE_CONTROLS(ch, letter)						\
	AES42HAT_AUTOMUTE_SWITCH(ch, letter, "No Lock", AUTOMUTE_NOLOCK),		\
	AES42HAT_AUTOMUTE_SWITCH(ch, letter, "Non-Audio", AUTOMUTE_NONAUDIO),		\
	AES42HAT_AUTOMUTE_SWITCH(ch, letter, "Invalid", AUTOMUTE_INVALID),		\
	{ .iface = SNDRV_CTL_ELEM_IFACE_MIXER, .name = "AES " letter " Auto-Muted",	\
	  .access = SNDRV_CTL_ELEM_ACCESS_READ, .info = aes42hat_automuted_info,	\
	  .get = aes42hat_automuted_get, .private_value = CH_PV(ch, 0) }

/* four per channel, the state last */
static const struct snd_kcontrol_new aes42hat_automute_controls[] = {
	AES42HAT_AUTOMUTE_CONTROLS(0, "A"),
	AES42HAT_AUTOMUTE_CONTROLS(1, "B"),
	AES42HAT_AUTOMUTE_CONTROLS(2, "C"),
	AES42HAT_AUTOMUTE_CONTROLS(3, "D"),
};

/* Component probe: add the IEC958 controls straight to the card (private
 * data = component, like the component controls), with firmware 12 the
 * mutes, with firmware 13 the SRC's processing, with firmware 14 the
 * receive errors, with firmware 16 the automatic mute, and with firmware 6
 * the receive path controls, whose pointers the notifications need; then start
 * the SRC bypass policy. */
static int aes42hat_component_probe(struct snd_soc_component *component)
{
	struct aes42hat *hat = snd_soc_component_get_drvdata(component);
	struct snd_card *card = component->card->snd_card;
	struct snd_kcontrol *kc;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(aes42hat_iec958_controls); i++) {
		const struct snd_kcontrol_new *k = &aes42hat_iec958_controls[i];

		kc = snd_ctl_new1(k, component);
		ret = snd_ctl_add(card, kc);
		if (ret)
			return ret;
		if (k->put == aes42hat_iec958_put && (PV_X(k->private_value) & CS_RIGHT))
			hat->kc_tx_right[PV_CH(k->private_value)] = kc;
	}
	for (i = 0; hat->has_mute && i < ARRAY_SIZE(aes42hat_mute_controls); i++) {
		ret = snd_ctl_add(card, snd_ctl_new1(&aes42hat_mute_controls[i], component));
		if (ret)
			return ret;
	}
	for (i = 0; hat->has_src && i < ARRAY_SIZE(aes42hat_src_controls); i++) {
		ret = snd_ctl_add(card, snd_ctl_new1(&aes42hat_src_controls[i], component));
		if (ret)
			return ret;
	}
	hat->card = card;
	if (!hat->has_rxpath)
		return 0;

	for (i = 0; i < ARRAY_SIZE(aes42hat_rxpath_controls); i++) {
		struct aes42hat_rx *r = &hat->rx[i / 3];

		kc = snd_ctl_new1(&aes42hat_rxpath_controls[i], component);
		ret = snd_ctl_add(card, kc);
		if (ret)
			return ret;
		if (i % 3 == 1)
			r->kc_lock = kc;
		else if (i % 3 == 2)
			r->kc_bypass = kc;
	}
	for (i = 0; hat->has_rxerr && i < ARRAY_SIZE(aes42hat_rxerr_controls); i++) {
		kc = snd_ctl_new1(&aes42hat_rxerr_controls[i], component);
		ret = snd_ctl_add(card, kc);
		if (ret)
			return ret;
		hat->rx[i].kc_err = kc;
	}
	for (i = 0; hat->has_automute && i < ARRAY_SIZE(aes42hat_automute_controls); i++) {
		kc = snd_ctl_new1(&aes42hat_automute_controls[i], component);
		ret = snd_ctl_add(card, kc);
		if (ret)
			return ret;
		if (i % 4 == 3)
			hat->rx[i / 4].kc_muted = kc;
	}
	/* start from the SRC on all channels */
	mutex_lock(&hat->lock);
	for (i = 0; i < AES42HAT_CHANNELS; i++) {
		i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(i) + CTL_CH_RXPATH, 0);
		hat->rx[i].bypass = false;
		hat->rx[i].freq_lock = false;
		hat->rx[i].good = 0;
		hat->rx[i].prev_valid = false;
		hat->rx[i].err_seen = false;
		srcset_apply(hat, i);
		if (hat->has_automute)
			i2c_smbus_write_byte_data(hat->ctl, CTL_CHANNEL(i) + CTL_CH_AUTOMUTE,
						  hat->rx[i].automute);
	}
	hat->meas_seen = false;
	mutex_unlock(&hat->lock);
	schedule_delayed_work(&hat->rx_work, msecs_to_jiffies(AES42HAT_RX_POLL_MS));
	return 0;
}

static void aes42hat_component_remove(struct snd_soc_component *component)
{
	struct aes42hat *hat = snd_soc_component_get_drvdata(component);

	if (hat->has_rxpath)
		cancel_delayed_work_sync(&hat->rx_work);
	mutex_lock(&hat->lock);
	hat->card = NULL;
	memset(hat->kc_tx_right, 0, sizeof(hat->kc_tx_right));
	mutex_unlock(&hat->lock);
}

static SOC_ENUM_SINGLE_EXT_DECL(aes42hat_source_enum, aes42hat_source_texts);
static SOC_ENUM_SINGLE_EXT_DECL(aes42hat_console_enum, aes42hat_console_texts);

static const struct snd_kcontrol_new aes42hat_controls[] = {
	SOC_ENUM_EXT("Clock Source", aes42hat_source_enum, aes42hat_source_get, aes42hat_source_put),
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "External Rate",
		.access = SNDRV_CTL_ELEM_ACCESS_READ | SNDRV_CTL_ELEM_ACCESS_VOLATILE,
		.info = aes42hat_rate_info,
		.get = aes42hat_ext_rate_get,
	},
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Clock Locked",
		.access = SNDRV_CTL_ELEM_ACCESS_READ | SNDRV_CTL_ELEM_ACCESS_VOLATILE,
		.info = snd_ctl_boolean_mono_info,
		.get = aes42hat_locked_get,
	},
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Sample Rate",
		.access = SNDRV_CTL_ELEM_ACCESS_READ | SNDRV_CTL_ELEM_ACCESS_VOLATILE,
		.info = aes42hat_rate_info,
		.get = aes42hat_rate_get,
	},
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name = "Master Clock",
		.access = SNDRV_CTL_ELEM_ACCESS_READ | SNDRV_CTL_ELEM_ACCESS_VOLATILE,
		.info = aes42hat_mclk_info,
		.get = aes42hat_mclk_get,
	},
	AES42HAT_CHANNEL_CONTROLS(0, "A"),
	AES42HAT_CHANNEL_CONTROLS(1, "B"),
	AES42HAT_CHANNEL_CONTROLS(2, "C"),
	AES42HAT_CHANNEL_CONTROLS(3, "D"),
	SOC_ENUM_EXT("Console Channel", aes42hat_console_enum, aes42hat_console_get, aes42hat_console_put),
	AES42HAT_LOOPBACK_CONTROLS(0, "A"),
	AES42HAT_LOOPBACK_CONTROLS(1, "B"),
	AES42HAT_LOOPBACK_CONTROLS(2, "C"),
	AES42HAT_LOOPBACK_CONTROLS(3, "D"),
};

/* --- DAI ----------------------------------------------------------------- */

static int aes42hat_startup(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	struct aes42hat *hat = snd_soc_component_get_drvdata(dai->component);
	int ret = 0;

	mutex_lock(&hat->lock);
	if (!source_sets_rate(hat->source))	/* the external source sets the rate */
		ret = snd_pcm_hw_constraint_single(substream->runtime, SNDRV_PCM_HW_PARAM_RATE,
						   hat->ext_rate);
	if (ret >= 0) {
		hat->streams++;
		ret = 0;
	}
	mutex_unlock(&hat->lock);
	return ret;
}

static void aes42hat_shutdown(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	struct aes42hat *hat = snd_soc_component_get_drvdata(dai->component);

	mutex_lock(&hat->lock);
	hat->streams--;
	mutex_unlock(&hat->lock);
}

static int aes42hat_hw_params(struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params,
			      struct snd_soc_dai *dai)
{
	struct aes42hat *hat = snd_soc_component_get_drvdata(dai->component);
	unsigned int rate = params_rate(params);
	int ret = 0;

	if (rate < AES42HAT_RATE_MIN || rate > AES42HAT_RATE_MAX)
		return -EINVAL;
	mutex_lock(&hat->lock);
	if (!source_sets_rate(hat->source))
		ret = rate == hat->ext_rate ? 0 : -EINVAL;
	else if (rate == hat->rate && hat->mclk)
		ret = 0;
	else if (hat->source == SRC_PTP)
		ret = aes42hat_set_ptp(hat, rate);
	else
		ret = aes42hat_set_internal(hat, rate);
	if (!ret && substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		hat->tx_width = params_width(params);
		aes42hat_cs_sync(hat);
	}
	mutex_unlock(&hat->lock);
	return ret;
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
	.startup = aes42hat_startup,
	.shutdown = aes42hat_shutdown,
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
	.probe = aes42hat_component_probe,
	.remove = aes42hat_component_remove,
	.controls = aes42hat_controls,
	.num_controls = ARRAY_SIZE(aes42hat_controls),
	.endianness = 1,
};

/* --- interface to the servo for AES sources ------------------------------ */

static const char * const aes42hat_servo_texts[] = { "off", "unlocked", "locked" };

static ssize_t servo_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct aes42hat *hat = dev_get_drvdata(dev);
	const struct aes42hat_rx *r;
	int ch, n;

	mutex_lock(&hat->lock);		/* not in the middle of a clock change */
	if (!aes42hat_steered(hat)) {
		n = sysfs_emit(buf, "off\n");
		goto out;
	}
	ch = hat->source - SRC_AES_A;
	r = &hat->rx[ch];
	n = sysfs_emit(buf, "%s %c %u %u ", hat->holdover ? "hold" : "run", 'A' + ch,
		       hat->rate, hat->windows);
	if (r->prev_valid && r->prev_dev != S16_MIN)
		n += sysfs_emit_at(buf, n, "%d %d\n", r->prev_phase, r->prev_dev);
	else
		n += sysfs_emit_at(buf, n, "- -\n");
out:
	mutex_unlock(&hat->lock);
	return n;
}

/* Without the lock: a clock change can take longer than the servo should wait */
static ssize_t servo_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct aes42hat *hat = dev_get_drvdata(dev);
	int i = sysfs_match_string(aes42hat_servo_texts, buf);

	if (i < 0)
		return i;
	WRITE_ONCE(hat->servo_locked, i == 2);
	WRITE_ONCE(hat->servo_time, jiffies);
	WRITE_ONCE(hat->servo_seen, i != 0);
	return count;
}
static DEVICE_ATTR_RW(servo);

static struct attribute *aes42hat_attrs[] = {
	&dev_attr_servo.attr,
	NULL
};
ATTRIBUTE_GROUPS(aes42hat);

/* --- probe --------------------------------------------------------------- */

static void aes42hat_gpclk_off_action(void *data)
{
	aes42hat_gpclk_off(data);
}

/* At unbind, MCLK goes on from the CS2000 (needs it, so before its removal) */
static void aes42hat_host_mclk_action(void *data)
{
	struct aes42hat *hat = data;

	if (!hat->mclk_on)
		return;
	if (cs2000_setup(hat, hat->mclk ?: 512 * 48000, 0, 1, 0, CS2000_TIMEOUT_REF) ||
	    aes42hat_host_mclk_off(hat))
		dev_warn(&hat->ctl->dev, "clock synthesizer didn't take over MCLK\n");
}

/* The clocks for MCLK from the host: all of them, or none is used */
static int aes42hat_get_mclk(struct device *dev, struct aes42hat *hat)
{
	hat->mclk_gp = devm_clk_get_optional(dev, "mclk");
	if (IS_ERR(hat->mclk_gp))
		return dev_err_probe(dev, PTR_ERR(hat->mclk_gp), "host clock for MCLK\n");
	hat->mclk_i2s = devm_clk_get_optional(dev, "mclk-i2s");
	if (IS_ERR(hat->mclk_i2s))
		return dev_err_probe(dev, PTR_ERR(hat->mclk_i2s), "parent of the host clock for MCLK\n");
	hat->mclk_pll = devm_clk_get_optional(dev, "mclk-pll");
	if (IS_ERR(hat->mclk_pll))
		return dev_err_probe(dev, PTR_ERR(hat->mclk_pll), "PLL of the host clock for MCLK\n");
	return 0;
}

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

	/* Word clock input off (deasserted); released from reset, the control
	 * processor's firmware answers I2C within a few ms. */
	hat->wien = devm_gpiod_get_optional(dev, "wien", GPIOD_OUT_LOW);
	if (IS_ERR(hat->wien))
		return dev_err_probe(dev, PTR_ERR(hat->wien), "word clock enable GPIO\n");
	/* PTP needs the host clock for RCLK and the pin states to route it */
	hat->gpclk = devm_clk_get_optional(dev, "gpclk");
	if (IS_ERR(hat->gpclk))
		return dev_err_probe(dev, PTR_ERR(hat->gpclk), "host clock for RCLK\n");
	ret = aes42hat_get_mclk(dev, hat);
	if (ret)
		return ret;
	hat->pinctrl = devm_pinctrl_get(dev);
	if (!IS_ERR(hat->pinctrl)) {
		/* Own state names: ASoC selects "default" whenever a stream opens */
		hat->pins_default = pinctrl_lookup_state(hat->pinctrl, "rclk-in");
		hat->pins_gpclk = pinctrl_lookup_state(hat->pinctrl, "rclk-gpclk");
		if (IS_ERR(hat->pins_default) || IS_ERR(hat->pins_gpclk))
			hat->pins_default = hat->pins_gpclk = NULL;
		else
			pinctrl_select_state(hat->pinctrl, hat->pins_default);
		hat->pins_mclk = pinctrl_lookup_state(hat->pinctrl, "mclk-gpclk");
		if (IS_ERR(hat->pins_mclk) || !hat->pins_default ||
		    !hat->mclk_gp || !hat->mclk_i2s || !hat->mclk_pll)
			hat->pins_mclk = NULL;
	} else {
		hat->pinctrl = NULL;
	}
	if (hat->gpclk && !hat->pins_gpclk)
		dev_warn(dev, "no pin states rclk-in/rclk-gpclk: PTP not available\n");
	ret = devm_add_action_or_reset(dev, aes42hat_gpclk_off_action, hat);
	if (ret)
		return ret;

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
	hat->has_rxpath = ret >= CTL_RXPATH_VERSION;
	hat->has_mute = ret >= CTL_MUTE_VERSION;
	hat->has_src = ret >= CTL_SRC_VERSION;
	hat->has_rxerr = ret >= CTL_RXERR_VERSION;
	hat->has_automute = ret >= CTL_AUTOMUTE_VERSION;
	INIT_DELAYED_WORK(&hat->rx_work, aes42hat_rx_work);

	hat->cs2000 = devm_i2c_new_dummy_device(dev, client->adapter, CS2000_ADDR);
	if (IS_ERR(hat->cs2000))
		return dev_err_probe(dev, PTR_ERR(hat->cs2000), "clock synthesizer address busy\n");
	ret = i2c_smbus_read_byte_data(hat->cs2000, 0x01);	/* device ID and revision */
	if (ret < 0)
		return dev_err_probe(dev, ret, "clock synthesizer not responding\n");
	ret = devm_add_action_or_reset(dev, aes42hat_host_mclk_action, hat);
	if (ret)
		return ret;

	for (i = 0; i < AES42HAT_CHANNELS; i++)
		hat->remote_done[i] = jiffies;
	for (i = 0; i < AES42HAT_CHANNELS; i++)
		memset(hat->srcset[i].vol, AES42HAT_VOL_MAX, sizeof(hat->srcset[i].vol));
	for (i = 0; i < AES42HAT_CHANNELS; i++)	/* what can't be audio */
		hat->rx[i].automute = AUTOMUTE_NOLOCK | AUTOMUTE_NONAUDIO;

	/* Transmitted channel status: professional baseline, written with the
	 * initial clock setup; zero again at unbind */
	for (i = 0; i < AES42HAT_CHANNELS; i++) {
		cs_baseline(hat->tx_cs[i][0]);
		hat->tx_link[i] = true;		/* right follows left */
	}
	ret = devm_add_action_or_reset(dev, aes42hat_cs_clear_action, hat);
	if (ret)
		return ret;

	/* Start from the internal clock at 48 kHz, no receiver on RCLK */
	ret = ctl_select_rclk(hat, -1, false);
	if (!ret)
		ret = aes42hat_set_internal(hat, 48000);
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
		.dev_groups = aes42hat_groups,
	},
	.probe = aes42hat_probe,
	.id_table = aes42hat_id,
};
module_i2c_driver(aes42hat_driver);

MODULE_DESCRIPTION("ASoC codec driver for the AES42HAT");
MODULE_AUTHOR("Stefan Heinzmann");
MODULE_LICENSE("GPL");
