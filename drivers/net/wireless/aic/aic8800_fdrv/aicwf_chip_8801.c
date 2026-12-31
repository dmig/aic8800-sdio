// SPDX-License-Identifier: GPL-2.0
/* AIC8801 settings derived from AIC's SDIO driver and wireless RFC v4. */
#include <linux/firmware.h>
#include <linux/ieee80211.h>
#include <linux/module.h>
#include "aicwf_chip_ops.h"
#include "aicwf_defs.h"
#include "aicwf_msg_tx.h"

#define AIC8801_CONFIG "aic8800_sdio/aic_userconfig.txt"
MODULE_FIRMWARE(AIC8801_CONFIG);

static int aic8801_init_capa(struct aicwf_hw *hw)
{
	if (hw->mod_params->he_mcs_map == IEEE80211_HE_MCS_SUPPORT_0_11)
		hw->mod_params->he_mcs_map = IEEE80211_HE_MCS_SUPPORT_0_9;
	hw->mod_params->use_80 = false;
	hw->mod_params->sgi80 = false;
	return 0;
}

static int aic8801_parse(struct nvram_info_t *nv, char *key, char *val)
{
	if (!strcmp(key, "enable"))
		return kstrtou8(val, 10, &nv->txpwr_idx.enable);
	if (!strcmp(key, "dsss"))
		return kstrtou8(val, 10, &nv->txpwr_idx.dsss);
	if (!strcmp(key, "ofdmlowrate_2g4"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdmlowrate_2g4);
	if (!strcmp(key, "ofdm64qam_2g4"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdm64qam_2g4);
	if (!strcmp(key, "ofdm256qam_2g4"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdm256qam_2g4);
	if (!strcmp(key, "ofdm1024qam_2g4"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdm1024qam_2g4);
	if (!strcmp(key, "ofdmlowrate_5g"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdmlowrate_5g);
	if (!strcmp(key, "ofdm64qam_5g"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdm64qam_5g);
	if (!strcmp(key, "ofdm256qam_5g"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdm256qam_5g);
	if (!strcmp(key, "ofdm1024qam_5g"))
		return kstrtou8(val, 10, &nv->txpwr_idx.ofdm1024qam_5g);
	if (!strcmp(key, "ofst_enable"))
		return kstrtou8(val, 10, &nv->txpwr_ofst.enable);
	if (!strcmp(key, "ofst_chan_1_4"))
		return kstrtos8(val, 10, &nv->txpwr_ofst.chan_1_4);
	if (!strcmp(key, "ofst_chan_5_9"))
		return kstrtos8(val, 10, &nv->txpwr_ofst.chan_5_9);
	if (!strcmp(key, "ofst_chan_10_13"))
		return kstrtos8(val, 10, &nv->txpwr_ofst.chan_10_13);
	if (!strcmp(key, "ofst_chan_36_64"))
		return kstrtos8(val, 10, &nv->txpwr_ofst.chan_36_64);
	if (!strcmp(key, "ofst_chan_100_120"))
		return kstrtos8(val, 10, &nv->txpwr_ofst.chan_100_120);
	if (!strcmp(key, "ofst_chan_122_140"))
		return kstrtos8(val, 10, &nv->txpwr_ofst.chan_122_140);
	if (!strcmp(key, "ofst_chan_142_165"))
		return kstrtos8(val, 10, &nv->txpwr_ofst.chan_142_165);
	if (!strcmp(key, "xtal_enable"))
		return kstrtou8(val, 10, &nv->xtal_cap.enable);
	if (!strcmp(key, "xtal_cap"))
		return kstrtou8(val, 10, &nv->xtal_cap.xtal_cap);
	if (!strcmp(key, "xtal_cap_fine"))
		return kstrtou8(val, 10, &nv->xtal_cap.xtal_cap_fine);
	return 0;
}

/* STACK_START supplies the module selector, after platform initialization. */
static int aic8801_load_config(struct aicwf_hw *hw)
{
	const char *prefix = hw->vendor_info == 0x21 ? "module1_" : "module0_";
	const struct firmware *fw;
	char *buf, *cursor, *line;
	int ret;

	ret = request_firmware(&fw, AIC8801_CONFIG, hw->dev);
	if (ret)
		return ret;
	buf = kstrndup(fw->data, fw->size, GFP_KERNEL);
	release_firmware(fw);
	if (!buf)
		return -ENOMEM;

	cursor = buf;
	while ((line = strsep(&cursor, "\n"))) {
		char *key, *val;

		line = strim(strsep(&line, "#"));
		if (!str_has_prefix(line, prefix))
			continue;
		val = line + strlen(prefix);
		key = strsep(&val, "=");
		if (!val)
			continue;
		ret = aic8801_parse(&hw->nvram, strim(key), strim(val));
		if (ret) {
			dev_err(hw->dev, "invalid AIC8801 setting %s\n", key);
			break;
		}
	}
	kfree(buf);
	return ret;
}

static int aic8801_set_rf_config(struct aicwf_hw *hw, struct mm_set_rf_calib_cfm *cfm)
{
	int ret;

	ret = aic8801_load_config(hw);
	if (ret)
		return ret;
	ret = aicwf_send_8801_power(hw);
	if (ret)
		return ret;
	return aicwf_send_rf_calib_req(hw, cfm);
}

static void aic8801_calib(struct mm_set_rf_calib_req *req)
{
	req->cal_cfg_24g = 0xbf;
	req->cal_cfg_5g = 0x3f;
}

static int aic8801_start(struct aicwf_hw *hw, struct mm_set_stack_start_cfm *cfm)
{
	return aicwf_send_set_stack_start_req(hw, 1, 0, CO_BIT(5), 0, cfm);
}

const struct aic_chip_ops aic_chip_aic8801_ops = {
	.name = "AIC8801",
	.init_capa = aic8801_init_capa,
	.set_rf_calib_cfg = aic8801_calib,
	.set_rf_config = aic8801_set_rf_config,
	.set_stack_start = aic8801_start,
};
