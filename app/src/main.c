/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/lora.h>
#include <zephyr/drivers/lora/lr11xx_gnss.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>

LOG_MODULE_REGISTER(main, CONFIG_APP_LOG_LEVEL);

#define DEFAULT_LORA_NODE DT_ALIAS(lora0)
#define DEFAULT_GNSS_NODE DT_ALIAS(gnss0)

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_SCAN) && DT_NODE_HAS_STATUS_OKAY(DEFAULT_GNSS_NODE)
#define DEFAULT_RADIO_NODE DT_PARENT(DEFAULT_GNSS_NODE)
#define LR1120_GNSS_DT_CONSTELLATIONS \
	DT_PROP_OR(DEFAULT_GNSS_NODE, constellations, LR1120_GNSS_DEFAULT_CONSTELLATIONS)
#define LR1120_GNSS_DT_SCAN_MODE \
	DT_PROP_OR(DEFAULT_GNSS_NODE, scan_mode, LR11XX_GNSS_SCAN_SINGLE)
#define LR1120_GNSS_DT_RESULT_FIELDS \
	DT_PROP_OR(DEFAULT_GNSS_NODE, result_fields, LR1120_GNSS_DEFAULT_RESULT_FIELDS)
#define LR1120_GNSS_DT_FREQ_SEARCH_SPACE \
	DT_PROP_OR(DEFAULT_GNSS_NODE, frequency_search_space, \
		   LR11XX_GNSS_FREQUENCY_SEARCH_SPACE_250_HZ)
#define LR1120_GNSS_DT_MAX_SATELLITES \
	DT_PROP_OR(DEFAULT_GNSS_NODE, max_satellites, 10)
#else
#define DEFAULT_RADIO_NODE DEFAULT_LORA_NODE
#define LR1120_GNSS_DT_CONSTELLATIONS \
	DT_PROP_OR(DEFAULT_RADIO_NODE, gnss_constellations, LR1120_GNSS_DEFAULT_CONSTELLATIONS)
#define LR1120_GNSS_DT_SCAN_MODE \
	DT_PROP_OR(DEFAULT_RADIO_NODE, gnss_scan_mode, LR11XX_GNSS_SCAN_SINGLE)
#define LR1120_GNSS_DT_RESULT_FIELDS \
	DT_PROP_OR(DEFAULT_RADIO_NODE, gnss_result_fields, LR1120_GNSS_DEFAULT_RESULT_FIELDS)
#define LR1120_GNSS_DT_FREQ_SEARCH_SPACE \
	DT_PROP_OR(DEFAULT_RADIO_NODE, gnss_frequency_search_space, \
		   LR11XX_GNSS_FREQUENCY_SEARCH_SPACE_250_HZ)
#define LR1120_GNSS_DT_MAX_SATELLITES \
	DT_PROP_OR(DEFAULT_RADIO_NODE, gnss_max_satellites, 10)
#endif

BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(DEFAULT_RADIO_NODE),
	     "No default LoRa radio specified in devicetree");

#define LORA_FREQUENCY_HZ 915100000U
#define LR1120_GNSS_DEFAULT_CONSTELLATIONS \
	(LR11XX_GNSS_CONSTELLATION_GPS | LR11XX_GNSS_CONSTELLATION_BEIDOU)
#define LR1120_GNSS_DEFAULT_RESULT_FIELDS \
	(LR11XX_GNSS_RESULT_DOPPLER_ENABLE | \
	 LR11XX_GNSS_RESULT_DOPPLER_EXTENDED | \
	 LR11XX_GNSS_RESULT_DEMODULATE_TIME)
#define LR1120_GNSS_SERVICE_MSG_MAX_BYTES 255U

#ifndef CONFIG_APP_LR1120_GNSS_CONSTELLATIONS_OVERRIDE
#define CONFIG_APP_LR1120_GNSS_CONSTELLATIONS_OVERRIDE 0
#endif

#ifndef CONFIG_APP_LR1120_GNSS_SCAN_PERIOD_S
#define CONFIG_APP_LR1120_GNSS_SCAN_PERIOD_S 300
#endif

#ifndef CONFIG_APP_LR1120_GNSS_MAX_CYCLES
#define CONFIG_APP_LR1120_GNSS_MAX_CYCLES 0
#endif

static uint8_t payload[] = "lr1120-native-0";
static uint8_t gnss_raw[LR11XX_GNSS_RAW_RESULT_MAX_SIZE];
static uint8_t gnss_cumulative_timing[LR11XX_GNSS_CUMULATIVE_TIMING_SIZE];
static struct lr11xx_gnss_detected_satellite gnss_sats[32];
static bool gnss_time_seeded;
#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_VISIBLE_SATELLITES)
static struct lr11xx_gnss_visible_satellite
	gnss_visible_sats[LR11XX_GNSS_MAX_VISIBLE_SATELLITES];
#endif
#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_PUSH_DMC)
static uint8_t gnss_dmc_msg[LR1120_GNSS_SERVICE_MSG_MAX_BYTES];
#endif
#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_PUSH_SOLVER)
static uint8_t gnss_solver_msg[LR1120_GNSS_SERVICE_MSG_MAX_BYTES];
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_FULL_ALMANAC_UPDATE)
#include "lr1120_full_almanac.inc"
BUILD_ASSERT(sizeof(gnss_full_almanac) == LR11XX_GNSS_FULL_ALMANAC_UPDATE_SIZE,
	     "lr1120_full_almanac.inc must define a 2580-byte gnss_full_almanac");
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_READ_ALMANAC_RECORDS)
static uint8_t gnss_almanac_records[CONFIG_APP_LR1120_GNSS_ALMANAC_READ_COUNT *
				    LR11XX_GNSS_SINGLE_ALMANAC_READ_SIZE];
#endif

#define LORA_PAYLOAD_LEN (sizeof(payload) - 1U)
#define GNSS_RAW_HEX_BYTES_PER_LINE 32U

static void print_gnss_raw_hex(const uint8_t *raw, uint16_t raw_len)
{
	printk("LR1120_GNSS_RAW_HEX_BEGIN len=%u\n", raw_len);

	for (uint16_t off = 0; off < raw_len; off += GNSS_RAW_HEX_BYTES_PER_LINE) {
		uint16_t line_len = raw_len - off;

		if (line_len > GNSS_RAW_HEX_BYTES_PER_LINE) {
			line_len = GNSS_RAW_HEX_BYTES_PER_LINE;
		}

		printk("LR1120_GNSS_RAW_HEX ");
		for (uint16_t i = 0; i < line_len; i++) {
			printk("%02x", raw[off + i]);
		}
		printk("\n");
	}

	printk("LR1120_GNSS_RAW_HEX_END\n");
}

static void print_gnss_cumulative_timing_hex(const uint8_t *raw, uint16_t raw_len)
{
	printk("LR1120_GNSS_CUMULATIVE_TIMING_HEX_BEGIN len=%u\n", raw_len);

	for (uint16_t off = 0; off < raw_len; off += GNSS_RAW_HEX_BYTES_PER_LINE) {
		uint16_t line_len = raw_len - off;

		if (line_len > GNSS_RAW_HEX_BYTES_PER_LINE) {
			line_len = GNSS_RAW_HEX_BYTES_PER_LINE;
		}

		printk("LR1120_GNSS_CUMULATIVE_TIMING_HEX ");
		for (uint16_t i = 0; i < line_len; i++) {
			printk("%02x", raw[off + i]);
		}
		printk("\n");
	}

	printk("LR1120_GNSS_CUMULATIVE_TIMING_HEX_END\n");
}

static void print_gnss_keep_sync_status(const struct device *lr1120_dev,
					const char *phase,
					const char *constellation_name,
					uint8_t constellation)
{
	struct lr11xx_gnss_keep_sync_status status;
	int ret;

	ret = lr11xx_gnss_read_keep_sync_status(lr1120_dev, constellation, &status);
	printk("LR1120_GNSS_KEEP_SYNC phase=%s constellation=%s mask=0x%02x "
	       "ret=%d visible_sats=%u time_elapsed_ms=%u\n",
	       phase, constellation_name, constellation, ret,
	       ret == 0 ? status.visible_satellites : 0,
	       ret == 0 ? status.time_elapsed_ms : 0);
}

static void print_gnss_almanac_status(const char *phase, int ret,
				      const struct lr11xx_gnss_almanac_status *status)
{
	if (ret < 0 || status == NULL) {
		printk("LR1120_GNSS_ALMANAC phase=%s ret=%d\n", phase, ret);
		return;
	}

	printk("LR1120_GNSS_ALMANAC phase=%s ret=%d "
	       "gps_status=%d gps_status_name=%s "
	       "gps_next_time_ms=%u gps_next_subframes=%u gps_next_sv_sub4=%u "
	       "gps_next_sv_sub5=%u gps_next_subframe_start=%u gps_to_update=%u "
	       "gps_update_mask=0x%08x gps_active_mask=0x%08x "
	       "beidou_status=%d beidou_status_name=%s "
	       "beidou_next_time_ms=%u beidou_next_subframes=%u "
	       "beidou_next_sv_sub4=%u beidou_next_sv_sub5=%u "
	       "beidou_next_subframe_start=%u beidou_to_update=%u "
	       "beidou_update_mask0=0x%08x beidou_update_mask1=0x%08x "
	       "beidou_active_mask0=0x%08x beidou_active_mask1=0x%08x "
	       "beidou_blacklist0=0x%08x beidou_blacklist1=0x%08x next_am_id=%u\n",
	       phase, ret,
	       status->gps_status,
	       lr11xx_gnss_almanac_status_name(status->gps_status),
	       status->next_gps_time_sat_to_update_ms,
	       status->next_gps_nb_subframe_to_demodulate,
	       status->next_gps_sat_id_to_update_in_sub_4,
	       status->next_gps_sat_id_to_update_in_sub_5,
	       status->next_gps_subframe_id_start,
	       status->nb_sat_gps_to_update,
	       status->sat_id_gps_to_update,
	       status->sat_id_gps_activated,
	       status->beidou_status,
	       lr11xx_gnss_almanac_status_name(status->beidou_status),
	       status->next_beidou_time_sat_to_update_ms,
	       status->next_beidou_nb_subframe_to_demodulate,
	       status->next_beidou_sat_id_to_update_in_sub_4,
	       status->next_beidou_sat_id_to_update_in_sub_5,
	       status->next_beidou_subframe_id_start,
	       status->nb_sat_beidou_to_update,
	       status->sat_id_beidou_to_update[0],
	       status->sat_id_beidou_to_update[1],
	       status->sat_id_beidou_activated[0],
	       status->sat_id_beidou_activated[1],
	       status->sat_id_beidou_black_list[0],
	       status->sat_id_beidou_black_list[1],
	       status->next_am_id);
}

static uint32_t gnss_almanac_next_update_ms(
	const struct lr11xx_gnss_almanac_status *status, uint8_t constellation)
{
	if (status == NULL) {
		return UINT32_MAX;
	}

	if (constellation == LR11XX_GNSS_CONSTELLATION_GPS) {
		return status->next_gps_time_sat_to_update_ms;
	}

	if (constellation == LR11XX_GNSS_CONSTELLATION_BEIDOU) {
		return status->next_beidou_time_sat_to_update_ms;
	}

	return UINT32_MAX;
}

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_PUSH_DMC) || \
	IS_ENABLED(CONFIG_APP_LR1120_GNSS_PUSH_SOLVER)
static int hex_nibble(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}

	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}

	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}

	return -EINVAL;
}

static bool is_hex_separator(char c)
{
	return c == ' ' || c == '\t' || c == ':' || c == '-' || c == '_' || c == ',';
}

static int parse_hex_payload(const char *hex, uint8_t *out, size_t out_size, size_t *out_len)
{
	size_t len = 0;
	int high = -1;

	if (hex == NULL || out == NULL || out_len == NULL) {
		return -EINVAL;
	}

	for (size_t i = 0; hex[i] != '\0'; i++) {
		int nibble;

		if (is_hex_separator(hex[i])) {
			continue;
		}

		if (high < 0 && hex[i] == '0' && (hex[i + 1] == 'x' || hex[i + 1] == 'X')) {
			i++;
			continue;
		}

		nibble = hex_nibble(hex[i]);
		if (nibble < 0) {
			return nibble;
		}

		if (high < 0) {
			high = nibble;
			continue;
		}

		if (len >= out_size) {
			return -ENOMEM;
		}

		out[len++] = (uint8_t)((high << 4) | nibble);
		high = -1;
	}

	if (high >= 0) {
		return -EINVAL;
	}

	if (len == 0) {
		return -ENODATA;
	}

	*out_len = len;
	return 0;
}
#endif

static int configure_lora(const struct device *lora_dev, bool tx)
{
	struct lora_modem_config config = {
		.frequency = LORA_FREQUENCY_HZ,
		.bandwidth = BW_125_KHZ,
		.datarate = SF_10,
		.coding_rate = CR_4_5,
		.preamble_len = 8,
		.tx_power = 10,
		.tx = tx,
		.iq_inverted = false,
		.public_network = false,
	};

	return lora_config(lora_dev, &config);
}

static int run_rx(const struct device *lora_dev)
{
	uint8_t rx_buf[255];
	int16_t rssi;
	int8_t snr;
	int ret;

	ret = configure_lora(lora_dev, false);
	if (ret < 0) {
		LOG_ERR("LoRa RX config failed: %d", ret);
		return ret;
	}

	LOG_INF("LR1120 native-driver demo receiver ready at %u Hz", LORA_FREQUENCY_HZ);

	while (true) {
		ret = lora_recv(lora_dev, rx_buf, sizeof(rx_buf), K_FOREVER, &rssi, &snr);
		if (ret < 0) {
			LOG_ERR("LoRa receive failed: %d", ret);
			return ret;
		}

		LOG_INF("RX len=%d RSSI=%d dBm SNR=%d dB", ret, rssi, snr);
		LOG_HEXDUMP_INF(rx_buf, ret, "RX payload");
	}
}

static int run_tx(const struct device *lora_dev)
{
	int ret;

	ret = configure_lora(lora_dev, true);
	if (ret < 0) {
		LOG_ERR("LoRa TX config failed: %d", ret);
		return ret;
	}

	LOG_INF("LR1120 native-driver demo transmitter ready at %u Hz", LORA_FREQUENCY_HZ);
	LOG_INF("Expected packet airtime: %u ms", lora_airtime(lora_dev, LORA_PAYLOAD_LEN));

	while (true) {
		ret = lora_send(lora_dev, payload, LORA_PAYLOAD_LEN);
		if (ret < 0) {
			LOG_ERR("LoRa send failed: %d", ret);
			return ret;
		}

		LOG_INF("TX payload suffix=%c", payload[LORA_PAYLOAD_LEN - 1]);

		payload[LORA_PAYLOAD_LEN - 1] =
			(payload[LORA_PAYLOAD_LEN - 1] == '9') ? '0' :
								 payload[LORA_PAYLOAD_LEN - 1] + 1;
		k_sleep(K_SECONDS(1));
	}
}

static int run_gnss_scan(const struct device *lr1120_dev)
{
	const struct lr11xx_gnss_device_config *device_config =
		lr11xx_gnss_get_device_config(lr1120_dev);
	struct lr11xx_gnss_version version;
	struct lr11xx_gnss_time time;
	struct lr11xx_gnss_context_status context_status;
	struct lr11xx_gnss_almanac_status almanac_status;
	struct lr11xx_gnss_demod_status demod_status;
#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_ASSISTANCE_POSITION) || \
	IS_ENABLED(CONFIG_APP_LR1120_GNSS_VISIBLE_SATELLITES)
	struct lr11xx_gnss_assistance_position assistance_position;
#endif
	struct lr11xx_gnss_week_number_rollover week_number_rollover;
	enum lr11xx_gnss_scan_mode_launched last_scan_mode;
	enum lr11xx_gnss_frequency_search_space frequency_search_space;
	struct lr11xx_gnss_doppler_solver_result solver;
	struct lr11xx_gnss_scan_result result = {
		.raw = gnss_raw,
		.raw_size = sizeof(gnss_raw),
	};
	struct lr11xx_gnss_scan_config config = {
		.search_mode = LR11XX_GNSS_SEARCH_MID_EFFORT,
		.scan_mode = LR11XX_GNSS_SCAN_SINGLE,
		.constellations = LR1120_GNSS_DEFAULT_CONSTELLATIONS,
		.result_fields = LR1120_GNSS_DEFAULT_RESULT_FIELDS,
		.max_satellites = 10,
	};
	enum lr11xx_gnss_frequency_search_space requested_frequency_search_space =
		LR11XX_GNSS_FREQUENCY_SEARCH_SPACE_250_HZ;
	uint8_t supported_constellations;
	uint8_t used_constellations;
	uint8_t sats_count;
	uint8_t sats_print_count;
	int8_t gnss_rssi_dbm;
#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_ASSISTANCE_POSITION)
	uint32_t assistance_reset_delay_s;
#endif
	uint16_t almanac_period_days;
	int ret;

	if (device_config != NULL) {
		config.scan_mode = device_config->scan_mode;
		config.constellations = device_config->constellations;
		config.result_fields = device_config->result_fields;
		config.max_satellites = device_config->max_satellites;
		requested_frequency_search_space = device_config->frequency_search_space;
		printk("LR1120_GNSS_CONFIG_SOURCE source=child_device parent=%s\n",
		       device_config->mfd.parent != NULL ? device_config->mfd.parent->name : "null");
	} else {
		config.scan_mode = LR1120_GNSS_DT_SCAN_MODE;
		config.constellations = LR1120_GNSS_DT_CONSTELLATIONS;
		config.result_fields = LR1120_GNSS_DT_RESULT_FIELDS;
		config.max_satellites = LR1120_GNSS_DT_MAX_SATELLITES;
		requested_frequency_search_space = LR1120_GNSS_DT_FREQ_SEARCH_SPACE;
		printk("LR1120_GNSS_CONFIG_SOURCE source=legacy_dt\n");
	}

	ret = lr11xx_gnss_read_firmware_version(lr1120_dev, &version);
	if (ret < 0) {
		LOG_ERR("GNSS firmware read failed: %d", ret);
		return ret;
	}

	ret = lr11xx_gnss_read_supported_constellations(lr1120_dev, &supported_constellations);
	if (ret < 0) {
		LOG_ERR("GNSS constellation query failed: %d", ret);
		return ret;
	}

	if (CONFIG_APP_LR1120_GNSS_CONSTELLATIONS_OVERRIDE != 0) {
		config.constellations = CONFIG_APP_LR1120_GNSS_CONSTELLATIONS_OVERRIDE;
		printk("LR1120_GNSS_CONSTELLATIONS_OVERRIDE mask=0x%02x\n",
		       config.constellations);
	}
	config.constellations &= supported_constellations;
	LOG_INF("LR1120 GNSS FW=%u almanac=%u supported_constellations=0x%02x",
		version.firmware, version.almanac, supported_constellations);

	ret = lr11xx_gnss_set_frequency_search_space(lr1120_dev,
						     requested_frequency_search_space);
	if (ret < 0) {
		LOG_WRN("GNSS frequency search space set failed: %d", ret);
	} else {
		printk("LR1120_GNSS_SET_FREQ_SEARCH_SPACE value=%u\n",
		       requested_frequency_search_space);
	}

	ret = lr11xx_gnss_read_constellations(lr1120_dev, &used_constellations);
	if (ret < 0) {
		LOG_WRN("GNSS used constellation query failed: %d", ret);
	} else {
		printk("LR1120_GNSS_USED_CONSTELLATIONS mask=0x%02x\n", used_constellations);
	}

	ret = lr11xx_gnss_read_frequency_search_space(lr1120_dev, &frequency_search_space);
	if (ret < 0) {
		LOG_WRN("GNSS frequency search space read failed: %d", ret);
	} else {
		printk("LR1120_GNSS_FREQ_SEARCH_SPACE value=%u\n", frequency_search_space);
	}

	ret = lr11xx_gnss_read_rssi_test(lr1120_dev, &gnss_rssi_dbm);
	printk("LR1120_GNSS_RSSI_TEST ret=%d rssi_dbm=%d\n",
	       ret, ret == 0 ? gnss_rssi_dbm : 0);
	if (ret < 0) {
		LOG_WRN("GNSS RSSI test read failed: %d", ret);
	}

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_ASSISTANCE_POSITION)
	assistance_position.latitude_deg_1e7 =
		CONFIG_APP_LR1120_GNSS_ASSISTANCE_LATITUDE_DEG_1E7;
	assistance_position.longitude_deg_1e7 =
		CONFIG_APP_LR1120_GNSS_ASSISTANCE_LONGITUDE_DEG_1E7;
	config.use_assistance_position = true;
	config.assistance_position = assistance_position;

	if (CONFIG_APP_LR1120_GNSS_ASSISTANCE_RESET_DELAY_S > 0) {
		ret = lr11xx_gnss_config_delay_reset_assistance_position(
			lr1120_dev, CONFIG_APP_LR1120_GNSS_ASSISTANCE_RESET_DELAY_S);
		printk("LR1120_GNSS_ASSISTANCE_RESET_DELAY_SET ret=%d delay_s=%u\n",
		       ret, CONFIG_APP_LR1120_GNSS_ASSISTANCE_RESET_DELAY_S);
	}

	ret = lr11xx_gnss_set_assistance_position(lr1120_dev, &assistance_position);
	printk("LR1120_GNSS_ASSISTANCE_SET ret=%d lat_deg_1e7=%d lon_deg_1e7=%d\n",
	       ret, assistance_position.latitude_deg_1e7,
	       assistance_position.longitude_deg_1e7);
	ret = lr11xx_gnss_read_assistance_position(lr1120_dev, &assistance_position);
	printk("LR1120_GNSS_ASSISTANCE_READ ret=%d lat_deg_1e7=%d lon_deg_1e7=%d\n",
	       ret, ret == 0 ? assistance_position.latitude_deg_1e7 : 0,
	       ret == 0 ? assistance_position.longitude_deg_1e7 : 0);
	ret = lr11xx_gnss_read_delay_reset_assistance_position(
		lr1120_dev, &assistance_reset_delay_s);
	printk("LR1120_GNSS_ASSISTANCE_RESET_DELAY_READ ret=%d delay_s=%u\n",
	       ret, ret == 0 ? assistance_reset_delay_s : 0);
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_SET_TIME)
	if (gnss_time_seeded) {
		printk("LR1120_GNSS_SET_TIME skipped=1 reason=already_seeded "
		       "gps_time_s=%u accuracy_ms=%u\n",
		       CONFIG_APP_LR1120_GNSS_GPS_TIME,
		       CONFIG_APP_LR1120_GNSS_TIME_ACCURACY_MS);
	} else {
		ret = lr11xx_gnss_set_time(lr1120_dev, CONFIG_APP_LR1120_GNSS_GPS_TIME,
					   CONFIG_APP_LR1120_GNSS_TIME_ACCURACY_MS);
		if (ret < 0) {
			LOG_WRN("GNSS set time failed: %d", ret);
		} else {
			gnss_time_seeded = true;
			printk("LR1120_GNSS_SET_TIME skipped=0 gps_time_s=%u accuracy_ms=%u\n",
			       CONFIG_APP_LR1120_GNSS_GPS_TIME,
			       CONFIG_APP_LR1120_GNSS_TIME_ACCURACY_MS);
		}
	}
#endif

ret = lr11xx_gnss_read_week_number_rollover(lr1120_dev, &week_number_rollover);
printk("LR1120_GNSS_WEEK_ROLLOVER ret=%d status=%u rollover=%u\n",
       ret, ret == 0 ? week_number_rollover.status : 0,
       ret == 0 ? week_number_rollover.rollover : 0);

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_KEEP_SYNC_STATUS)
	if ((config.constellations & LR11XX_GNSS_CONSTELLATION_GPS) != 0) {
		print_gnss_keep_sync_status(lr1120_dev, "before_almanac_update", "gps",
					    LR11XX_GNSS_CONSTELLATION_GPS);
	}
	if ((config.constellations & LR11XX_GNSS_CONSTELLATION_BEIDOU) != 0) {
		print_gnss_keep_sync_status(lr1120_dev, "before_almanac_update", "beidou",
					    LR11XX_GNSS_CONSTELLATION_BEIDOU);
	}
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_VISIBLE_SATELLITES)
	struct lr11xx_gnss_assistance_position visible_position = {
		.latitude_deg_1e7 = CONFIG_APP_LR1120_GNSS_ASSISTANCE_LATITUDE_DEG_1E7,
		.longitude_deg_1e7 = CONFIG_APP_LR1120_GNSS_ASSISTANCE_LONGITUDE_DEG_1E7,
	};
	uint8_t visible_count = 0;
	uint8_t visible_print_count;

	ret = lr11xx_gnss_get_nb_visible_satellites(
		lr1120_dev, CONFIG_APP_LR1120_GNSS_GPS_TIME, &visible_position,
		CONFIG_APP_LR1120_GNSS_VISIBLE_CONSTELLATION, &visible_count);
	printk("LR1120_GNSS_VISIBLE_SATS ret=%d gps_time_s=%u constellation=0x%02x "
	       "lat_deg_1e7=%d lon_deg_1e7=%d count=%u\n",
	       ret, CONFIG_APP_LR1120_GNSS_GPS_TIME,
	       CONFIG_APP_LR1120_GNSS_VISIBLE_CONSTELLATION,
	       CONFIG_APP_LR1120_GNSS_ASSISTANCE_LATITUDE_DEG_1E7,
	       CONFIG_APP_LR1120_GNSS_ASSISTANCE_LONGITUDE_DEG_1E7,
	       ret == 0 ? visible_count : 0);
	if (ret == 0 && visible_count > 0) {
		visible_print_count = MIN(visible_count, ARRAY_SIZE(gnss_visible_sats));
		ret = lr11xx_gnss_read_visible_satellites(lr1120_dev, gnss_visible_sats,
							  visible_print_count);
		printk("LR1120_GNSS_VISIBLE_SATS_DOPPLER ret=%d count=%u\n",
		       ret, visible_print_count);
		if (ret == 0) {
			for (uint8_t i = 0; i < visible_print_count; i++) {
				printk("LR1120_GNSS_VISIBLE_SAT idx=%u id=%u "
				       "doppler_hz=%d doppler_error_hz=%d\n",
				       i, gnss_visible_sats[i].satellite_id,
				       gnss_visible_sats[i].doppler_hz,
				       gnss_visible_sats[i].doppler_error_hz);
			}
		}
	}
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_FETCH_TIME)
	ret = lr11xx_gnss_fetch_time(
		lr1120_dev, config.search_mode,
		(enum lr11xx_gnss_fetch_time_option)CONFIG_APP_LR1120_GNSS_FETCH_TIME_OPTION,
		K_SECONDS(90));
	printk("LR1120_GNSS_FETCH_TIME option=%u ret=%d\n",
	       CONFIG_APP_LR1120_GNSS_FETCH_TIME_OPTION, ret);
	if (ret < 0) {
		LOG_WRN("GNSS fetch time failed: %d", ret);
	}
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_PUSH_SOLVER)
	size_t solver_len;

	ret = parse_hex_payload(CONFIG_APP_LR1120_GNSS_SOLVER_HEX, gnss_solver_msg,
				sizeof(gnss_solver_msg), &solver_len);
	if (ret < 0) {
		printk("LR1120_GNSS_PUSH_SOLVER parse_ret=%d len=0\n", ret);
		LOG_WRN("GNSS solver hex parse failed: %d", ret);
	} else {
		ret = lr11xx_gnss_push_solver_msg(lr1120_dev, gnss_solver_msg, solver_len);
		printk("LR1120_GNSS_PUSH_SOLVER parse_ret=0 len=%u ret=%d\n",
		       (unsigned int)solver_len, ret);
		if (ret < 0) {
			LOG_WRN("GNSS solver push failed: %d", ret);
		}
	}
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_PUSH_DMC)
	size_t dmc_len;

	ret = parse_hex_payload(CONFIG_APP_LR1120_GNSS_DMC_HEX, gnss_dmc_msg,
				sizeof(gnss_dmc_msg), &dmc_len);
	if (ret < 0) {
		printk("LR1120_GNSS_PUSH_DMC parse_ret=%d len=0\n", ret);
		LOG_WRN("GNSS DMC hex parse failed: %d", ret);
	} else {
		ret = lr11xx_gnss_push_dmc_msg(lr1120_dev, gnss_dmc_msg, dmc_len);
		printk("LR1120_GNSS_PUSH_DMC parse_ret=0 len=%u ret=%d\n",
		       (unsigned int)dmc_len, ret);
		if (ret < 0) {
			LOG_WRN("GNSS DMC push failed: %d", ret);
		}
	}
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_FULL_ALMANAC_UPDATE)
	uint32_t target_almanac_crc;
	int context_ret;

	target_almanac_crc = ((uint32_t)gnss_full_almanac[6] << 24) |
			     ((uint32_t)gnss_full_almanac[5] << 16) |
			     ((uint32_t)gnss_full_almanac[4] << 8) |
			     gnss_full_almanac[3];

	context_ret = lr11xx_gnss_get_context_status(lr1120_dev, &context_status);
	if (context_ret == 0 &&
	    context_status.global_almanac_crc == target_almanac_crc) {
		printk("LR1120_GNSS_FULL_ALMANAC_UPDATE len=%u ret=0 "
		       "target_crc=0x%08x current_crc=0x%08x skipped=1\n",
		       (unsigned int)sizeof(gnss_full_almanac), target_almanac_crc,
		       context_status.global_almanac_crc);
	} else {
		ret = lr11xx_gnss_almanac_update(lr1120_dev, gnss_full_almanac,
						 sizeof(gnss_full_almanac));
		printk("LR1120_GNSS_FULL_ALMANAC_UPDATE len=%u ret=%d "
		       "target_crc=0x%08x context_ret=%d current_crc=0x%08x skipped=0\n",
		       (unsigned int)sizeof(gnss_full_almanac), ret, target_almanac_crc,
		       context_ret, context_ret == 0 ? context_status.global_almanac_crc : 0);
		if (ret < 0) {
			LOG_WRN("GNSS full almanac update failed: %d", ret);
		}
	}
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_READ_ALMANAC_RECORDS)
	ret = lr11xx_gnss_read_almanac_per_satellites(
		lr1120_dev, CONFIG_APP_LR1120_GNSS_ALMANAC_READ_START,
		CONFIG_APP_LR1120_GNSS_ALMANAC_READ_COUNT,
		gnss_almanac_records, sizeof(gnss_almanac_records));
	printk("LR1120_GNSS_ALMANAC_RECORDS start=%u count=%u len=%u ret=%d\n",
	       CONFIG_APP_LR1120_GNSS_ALMANAC_READ_START,
	       CONFIG_APP_LR1120_GNSS_ALMANAC_READ_COUNT,
	       (unsigned int)sizeof(gnss_almanac_records), ret);
	if (ret == 0) {
		for (uint8_t record = 0; record < CONFIG_APP_LR1120_GNSS_ALMANAC_READ_COUNT;
		     record++) {
			uint16_t off = record * LR11XX_GNSS_SINGLE_ALMANAC_READ_SIZE;
			uint16_t almanac_date = sys_get_le16(&gnss_almanac_records[off + 1]);

			printk("LR1120_GNSS_ALMANAC_RECORD_META id=%u date=%u\n",
			       CONFIG_APP_LR1120_GNSS_ALMANAC_READ_START + record,
			       almanac_date);
			printk("LR1120_GNSS_ALMANAC_RECORD_HEX id=%u ",
			       CONFIG_APP_LR1120_GNSS_ALMANAC_READ_START + record);
			for (uint8_t i = 0; i < LR11XX_GNSS_SINGLE_ALMANAC_READ_SIZE; i++) {
				printk("%02x", gnss_almanac_records[off + i]);
			}
			printk("\n");
		}
	}
#endif

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_ALMANAC_UPDATE_FROM_SAT)
	ret = lr11xx_gnss_set_almanac_update(lr1120_dev, config.constellations);
	if (ret < 0) {
		LOG_WRN("GNSS almanac update constellation set failed: %d", ret);
	} else {
		ret = lr11xx_gnss_read_almanac_update(lr1120_dev, &used_constellations);
		printk("LR1120_GNSS_ALMANAC_UPDATE_CONFIG constellations=0x%02x ret=%d\n",
		       ret == 0 ? used_constellations : 0, ret);
	}

	ret = lr11xx_gnss_read_almanac_update_period(
		lr1120_dev, LR11XX_GNSS_CONSTELLATION_GPS, LR11XX_GNSS_SV_TYPE_MEO,
		&almanac_period_days);
	printk("LR1120_GNSS_ALMANAC_UPDATE_PERIOD constellation=gps sv_type=meo "
	       "ret=%d days=%u\n",
	       ret, ret == 0 ? almanac_period_days : 0);

	ret = lr11xx_gnss_read_almanac_update_period(
		lr1120_dev, LR11XX_GNSS_CONSTELLATION_BEIDOU, LR11XX_GNSS_SV_TYPE_MEO,
		&almanac_period_days);
	printk("LR1120_GNSS_ALMANAC_UPDATE_PERIOD constellation=beidou sv_type=meo "
	       "ret=%d days=%u\n",
	       ret, ret == 0 ? almanac_period_days : 0);

	ret = lr11xx_gnss_read_almanac_update_period(
		lr1120_dev, LR11XX_GNSS_CONSTELLATION_BEIDOU, LR11XX_GNSS_SV_TYPE_IGSO,
		&almanac_period_days);
	printk("LR1120_GNSS_ALMANAC_UPDATE_PERIOD constellation=beidou sv_type=igso "
	       "ret=%d days=%u\n",
	       ret, ret == 0 ? almanac_period_days : 0);

	ret = lr11xx_gnss_read_almanac_status(lr1120_dev, &almanac_status);
	print_gnss_almanac_status("before_almanac_update_start", ret, &almanac_status);

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_WAIT_FOR_ALMANAC_SUBFRAME)
	uint32_t almanac_wait_ms = gnss_almanac_next_update_ms(&almanac_status,
							       config.constellations);

	if (ret < 0) {
		printk("LR1120_GNSS_ALMANAC_WAIT skipped=1 reason=status_error ret=%d\n",
		       ret);
	} else if (almanac_wait_ms == UINT32_MAX) {
		printk("LR1120_GNSS_ALMANAC_WAIT skipped=1 reason=no_schedule "
		       "constellations=0x%02x\n",
		       config.constellations);
	} else if (almanac_wait_ms == 0U) {
		printk("LR1120_GNSS_ALMANAC_WAIT skipped=1 reason=ready wait_ms=0\n");
	} else if (CONFIG_APP_LR1120_GNSS_ALMANAC_SUBFRAME_WAIT_LIMIT_MS == 0 ||
		   almanac_wait_ms >
		   CONFIG_APP_LR1120_GNSS_ALMANAC_SUBFRAME_WAIT_LIMIT_MS) {
		printk("LR1120_GNSS_ALMANAC_WAIT skipped=1 reason=over_limit "
		       "wait_ms=%u limit_ms=%u\n",
		       almanac_wait_ms,
		       CONFIG_APP_LR1120_GNSS_ALMANAC_SUBFRAME_WAIT_LIMIT_MS);
	} else {
		printk("LR1120_GNSS_ALMANAC_WAIT skipped=0 wait_ms=%u limit_ms=%u\n",
		       almanac_wait_ms,
		       CONFIG_APP_LR1120_GNSS_ALMANAC_SUBFRAME_WAIT_LIMIT_MS);
		k_sleep(K_MSEC(almanac_wait_ms));
		printk("LR1120_GNSS_ALMANAC_WAIT_DONE wait_ms=%u\n", almanac_wait_ms);
	}
#endif

	LOG_INF("Starting LR1120 GNSS almanac update from satellite");
	printk("LR1120_GNSS_ALMANAC_UPDATE_START constellations=0x%02x search=%u\n",
	       config.constellations, config.search_mode);
	ret = lr11xx_gnss_almanac_update_from_sat(lr1120_dev, config.constellations,
						  config.search_mode, K_SECONDS(120));
	printk("LR1120_GNSS_ALMANAC_UPDATE_DONE ret=%d\n", ret);
	if (ret < 0) {
		LOG_WRN("GNSS almanac update from satellite failed: %d", ret);
	}

	ret = lr11xx_gnss_read_almanac_status(lr1120_dev, &almanac_status);
	print_gnss_almanac_status("after_almanac_update_done", ret, &almanac_status);

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_KEEP_SYNC_STATUS)
	if ((config.constellations & LR11XX_GNSS_CONSTELLATION_GPS) != 0) {
		print_gnss_keep_sync_status(lr1120_dev, "after_almanac_update", "gps",
					    LR11XX_GNSS_CONSTELLATION_GPS);
	}
	if ((config.constellations & LR11XX_GNSS_CONSTELLATION_BEIDOU) != 0) {
		print_gnss_keep_sync_status(lr1120_dev, "after_almanac_update", "beidou",
					    LR11XX_GNSS_CONSTELLATION_BEIDOU);
	}
#endif
#endif

LOG_INF("Starting raw GNSS scan");
printk("LR1120_GNSS_SCAN_CONFIG search=%u scan_mode=%u constellations=0x%02x "
       "result_fields=0x%02x max_sats=%u\n",
	       config.search_mode, config.scan_mode, config.constellations,
	       config.result_fields, config.max_satellites);

	ret = lr11xx_gnss_scan(lr1120_dev, &config, &result, K_SECONDS(90));
	if (ret < 0) {
		LOG_ERR("GNSS scan failed: %d raw_len=%u", ret, result.raw_len);
		printk("LR1120_GNSS_SCAN_ERROR ret=%d raw_len=%u\n", ret, result.raw_len);
		printk("LR1120_GNSS_REPORT_END\n");
		return ret;
	}

	ret = lr11xx_gnss_read_constellations(lr1120_dev, &used_constellations);
	if (ret < 0) {
		LOG_WRN("GNSS used constellation query after scan failed: %d", ret);
	} else {
		printk("LR1120_GNSS_USED_CONSTELLATIONS_AFTER_SCAN mask=0x%02x\n",
		       used_constellations);
	}

	LOG_INF("GNSS scan done raw_len=%u destination=%u detected_sats=%u",
		result.raw_len, result.destination, result.detected_satellites);
	printk("LR1120_GNSS_SCAN_META fw=%u almanac=%u supported=0x%02x raw_len=%u "
	       "destination=%u detected_sats=%u\n",
	       version.firmware, version.almanac, supported_constellations, result.raw_len,
	       result.destination, result.detected_satellites);
	if (result.raw_len > 0) {
		switch (gnss_raw[0]) {
		case LR11XX_GNSS_DESTINATION_HOST:
			printk("LR1120_GNSS_DESTINATION name=host status=%u status_name=%s\n",
			       result.raw_len > 1 ? gnss_raw[1] : 0xff,
			       lr11xx_gnss_host_status_name(
				       (enum lr11xx_gnss_host_status)
				       (result.raw_len > 1 ? gnss_raw[1] : 0xff)));
			break;
		case LR11XX_GNSS_DESTINATION_SOLVER:
			printk("LR1120_GNSS_DESTINATION name=solver payload_len=%u\n",
			       result.raw_len - 1U);
			break;
		case LR11XX_GNSS_DESTINATION_DMC:
			printk("LR1120_GNSS_DESTINATION name=dmc opcode=%u payload_len=%u\n",
			       result.raw_len > 1 ? gnss_raw[1] : 0xff, result.raw_len - 1U);
			break;
		default:
			printk("LR1120_GNSS_DESTINATION name=unknown raw0=%u\n", gnss_raw[0]);
			break;
		}
	}
	print_gnss_raw_hex(gnss_raw, result.raw_len);

	ret = lr11xx_gnss_read_time(lr1120_dev, &time);
	if (ret < 0) {
		LOG_WRN("GNSS time read failed: %d", ret);
	} else {
		printk("LR1120_GNSS_TIME error=%u error_name=%s gps_time_s=%u "
		       "us_in_s=%u accuracy_us=%u\n",
		       time.error_code, lr11xx_gnss_time_status_name(time.error_code),
		       time.gps_time_s, time.us_in_s, time.time_accuracy_us);
	}

	ret = lr11xx_gnss_read_last_scan_mode_launched(lr1120_dev, &last_scan_mode);
	if (ret < 0) {
		LOG_WRN("GNSS last scan mode read failed: %d", ret);
	} else {
		printk("LR1120_GNSS_LAST_SCAN_MODE mode=%u mode_name=%s\n",
		       last_scan_mode, lr11xx_gnss_scan_mode_launched_name(last_scan_mode));
	}

	ret = lr11xx_gnss_get_context_status(lr1120_dev, &context_status);
	if (ret < 0) {
		LOG_WRN("GNSS context status read failed: %d", ret);
	} else {
		printk("LR1120_GNSS_CONTEXT fw=%u almanac_crc=0x%08x error=%u error_name=%s "
		       "almanac_update_gps=%u almanac_update_beidou=%u freq_search_space=%u\n",
		       context_status.firmware_version, context_status.global_almanac_crc,
		       context_status.error_code,
		       lr11xx_gnss_context_error_name(context_status.error_code),
		       context_status.almanac_update_gps,
		       context_status.almanac_update_beidou,
		       context_status.frequency_search_space);
	}

	ret = lr11xx_gnss_read_almanac_status(lr1120_dev, &almanac_status);
	if (ret < 0) {
		LOG_WRN("GNSS almanac status read failed: %d", ret);
	} else {
		print_gnss_almanac_status("after_scan", ret, &almanac_status);
	}

	ret = lr11xx_gnss_read_demod_status(lr1120_dev, &demod_status);
	if (ret < 0) {
		LOG_WRN("GNSS demod status read failed: %d", ret);
	} else {
		printk("LR1120_GNSS_DEMOD status=%d status_name=%s info=%u\n",
		       demod_status.status,
		       lr11xx_gnss_demod_status_name(demod_status.status),
		       demod_status.info);
	}

	ret = lr11xx_gnss_read_cumulative_timing(lr1120_dev, gnss_cumulative_timing,
						 sizeof(gnss_cumulative_timing));
	if (ret < 0) {
		LOG_WRN("GNSS cumulative timing read failed: %d", ret);
	} else {
		print_gnss_cumulative_timing_hex(gnss_cumulative_timing,
						 sizeof(gnss_cumulative_timing));
	}

	ret = lr11xx_gnss_read_detected_satellites(lr1120_dev, gnss_sats,
						   ARRAY_SIZE(gnss_sats), &sats_count);
	if (ret < 0) {
		LOG_WRN("GNSS detected-satellite read failed: %d", ret);
	} else {
		sats_print_count = sats_count;
		if (sats_print_count > ARRAY_SIZE(gnss_sats)) {
			sats_print_count = ARRAY_SIZE(gnss_sats);
		}

		for (uint8_t i = 0; i < sats_print_count; i++) {
			printk("LR1120_GNSS_SAT idx=%u id=%u cnr=%u doppler_hz=%d\n",
			       i, gnss_sats[i].satellite_id, gnss_sats[i].cnr,
			       gnss_sats[i].doppler_hz);
		}
	}

	ret = lr11xx_gnss_read_doppler_solver_result(lr1120_dev, &solver);
	if (ret < 0) {
		LOG_WRN("GNSS doppler solver read failed: %d", ret);
	} else {
		printk("LR1120_GNSS_DOPPLER_SOLVER error=%u error_name=%s sv_used=%u "
		       "one_shot_lat_raw=%u one_shot_lon_raw=%u one_shot_acc_raw=%u "
		       "one_shot_xtal_ppb=%u filtered_lat_raw=%u filtered_lon_raw=%u "
		       "filtered_acc_raw=%u filtered_xtal_ppb=%u\n",
		       solver.error_code,
		       lr11xx_gnss_doppler_solver_error_name(solver.error_code),
		       solver.satellites_used,
		       solver.one_shot_latitude_raw, solver.one_shot_longitude_raw,
		       solver.one_shot_accuracy_raw, solver.one_shot_xtal_ppb,
		       solver.filtered_latitude_raw, solver.filtered_longitude_raw,
		       solver.filtered_accuracy_raw, solver.filtered_xtal_ppb);
	}

	printk("LR1120_GNSS_REPORT_END\n");

	return 0;
}

static int run_gnss_periodic(const struct device *lr1120_dev)
{
	uint32_t cycle = 0;
	int last_ret = 0;

	while (true) {
		printk("LR1120_GNSS_CYCLE_START index=%u\n", cycle);
		last_ret = run_gnss_scan(lr1120_dev);
		printk("LR1120_GNSS_CYCLE_DONE index=%u ret=%d next_delay_s=%u\n",
		       cycle, last_ret, CONFIG_APP_LR1120_GNSS_SCAN_PERIOD_S);

		cycle++;
		if (CONFIG_APP_LR1120_GNSS_MAX_CYCLES > 0 &&
		    cycle >= CONFIG_APP_LR1120_GNSS_MAX_CYCLES) {
			return last_ret;
		}

		k_sleep(K_SECONDS(CONFIG_APP_LR1120_GNSS_SCAN_PERIOD_S));
	}
}

int main(void)
{
	const struct device *lora_dev;
	const struct device *gnss_dev;

#if IS_ENABLED(CONFIG_APP_LR1120_GNSS_SCAN) && DT_NODE_HAS_STATUS_OKAY(DEFAULT_GNSS_NODE)
	gnss_dev = DEVICE_DT_GET(DEFAULT_GNSS_NODE);

	if (!device_is_ready(gnss_dev)) {
		LOG_ERR("%s is not ready", gnss_dev->name);
		return 0;
	}

	lora_dev = lr11xx_gnss_get_parent(gnss_dev);
	printk("LR1120_GNSS_DEVICE name=%s parent=%s\n",
	       gnss_dev->name, lora_dev != NULL ? lora_dev->name : "null");
#else
	lora_dev = DEVICE_DT_GET(DEFAULT_RADIO_NODE);
	gnss_dev = lora_dev;
#endif

	printk("LR1120 LoRa native-driver demo boot\n");
	LOG_INF("LR1120 LoRa native-driver demo started");

	if (lora_dev == NULL || !device_is_ready(lora_dev)) {
		LOG_ERR("%s is not ready", lora_dev != NULL ? lora_dev->name : "LR1120 parent");
		return 0;
	}

	if (IS_ENABLED(CONFIG_APP_LR1120_GNSS_SCAN)) {
		if (IS_ENABLED(CONFIG_APP_LR1120_GNSS_PERIODIC)) {
			(void)run_gnss_periodic(gnss_dev);
		} else {
			(void)run_gnss_scan(gnss_dev);
		}
	} else if (IS_ENABLED(CONFIG_APP_LORA_RX)) {
		(void)run_rx(lora_dev);
	} else {
		(void)run_tx(lora_dev);
	}

	return 0;
}
