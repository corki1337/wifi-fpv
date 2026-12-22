/* SPDX-License-Identifier: GPL-2.0 */
struct mt792x_dev;
extern bool wfpv_sdr;
int wfpv_sdr_start(struct mt792x_dev *dev);
void wfpv_sdr_stop(struct mt792x_dev *dev);
void wfpv_sdr_suspend(void);
