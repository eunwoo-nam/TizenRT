/****************************************************************************
 *
 * Copyright 2026 Samsung Electronics All Rights Reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ****************************************************************************/

#include <errno.h>
#include <semaphore.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <netutils/netlib.h>
#include <wifi_manager/wifi_manager.h>

#include "bridge_wifi.h"

static sem_t g_connected_sem;
static sem_t g_scan_sem;
static int g_connected_result = -1;
static int g_scan_result = -1;
static int g_wifi_initialized;
static uint8_t g_scan_mac[6];
static char g_scan_ssid[33];

static void __sta_connected(wifi_manager_cb_msg_s msg, void *arg)
{
	(void)arg;
	g_connected_result = msg.res == WIFI_MANAGER_SUCCESS ? 0 : -1;
	sem_post(&g_connected_sem);
}

static void __sta_disconnected(wifi_manager_cb_msg_s msg, void *arg)
{
	(void)arg;
	printf("[UWB] Wi-Fi disconnected: result=%d reason=%u\n", msg.res, (unsigned int)msg.reason);
}

static void __softap_sta_joined(wifi_manager_cb_msg_s msg, void *arg)
{
	(void)arg;
	printf("[UWB] Station joined: %02x:%02x:%02x:%02x:%02x:%02x\n",
		msg.bssid[0], msg.bssid[1], msg.bssid[2], msg.bssid[3], msg.bssid[4], msg.bssid[5]);
}

static void __softap_sta_left(wifi_manager_cb_msg_s msg, void *arg)
{
	(void)arg;
	printf("[UWB] Station left: reason=%u\n", (unsigned int)msg.reason);
}

static void __scan_ap_done(wifi_manager_cb_msg_s msg, void *arg)
{
	wifi_manager_scan_info_s *item;
	char mac[18];

	(void)arg;
	g_scan_result = -1;
	if (msg.res == WIFI_MANAGER_SUCCESS) {
		snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x",
			g_scan_mac[0], g_scan_mac[1], g_scan_mac[2], g_scan_mac[3], g_scan_mac[4], g_scan_mac[5]);
		for (item = msg.scanlist; item != NULL; item = item->next) {
			if (strcmp(item->bssid, mac) == 0) {
				snprintf(g_scan_ssid, sizeof(g_scan_ssid), "%s", item->ssid);
				g_scan_result = 0;
				break;
			}
		}
	}
	sem_post(&g_scan_sem);
}

static wifi_manager_cb_s g_wifi_callbacks = {
	__sta_connected,
	__sta_disconnected,
	__softap_sta_joined,
	__softap_sta_left,
	__scan_ap_done
};

static int __initialize_wifi(void)
{
	wifi_manager_result_e result;

	if (g_wifi_initialized) {
		return 0;
	}

	sem_init(&g_connected_sem, 0, 0);
	sem_init(&g_scan_sem, 0, 0);
	result = wifi_manager_init(&g_wifi_callbacks);
	if (result != WIFI_MANAGER_SUCCESS) {
		printf("[UWB] wifi_manager_init failed: %d\n", result);
		return -1;
	}
	g_wifi_initialized = 1;
	return 0;
}

int bridge_wifi_start_softap(const char *ssid, const char *password, uint16_t channel)
{
	wifi_manager_softap_config_s config;
	wifi_manager_result_e result;

	if (__initialize_wifi() < 0) {
		return -1;
	}

	memset(&config, 0, sizeof(config));
	snprintf(config.ssid, sizeof(config.ssid), "%s", ssid);
	snprintf(config.passphrase, sizeof(config.passphrase), "%s", password);
	config.channel = channel;
	result = wifi_manager_set_mode(SOFTAP_MODE, &config);
	if (result != WIFI_MANAGER_SUCCESS) {
		printf("[UWB] SoftAP start failed: %d\n", result);
		return -1;
	}

	printf("[UWB] SoftAP started: SSID=%s channel=%d\n", config.ssid, config.channel);
	return 0;
}

int bridge_wifi_restart_softap(const char *ssid, const char *password, uint16_t channel)
{
	wifi_manager_set_mode(STA_MODE, NULL);
	return bridge_wifi_start_softap(ssid, password, channel);
}

int bridge_wifi_start_sta(void)
{
	return __initialize_wifi();
}

int bridge_wifi_connect_ap(const char *ssid, const char *password)
{
	wifi_manager_ap_config_s config;
	wifi_manager_result_e result;

	if (__initialize_wifi() < 0) {
		return -1;
	}

	memset(&config, 0, sizeof(config));
	snprintf(config.ssid, sizeof(config.ssid), "%s", ssid);
	config.ssid_length = strlen(config.ssid);
	snprintf(config.passphrase, sizeof(config.passphrase), "%s", password);
	config.passphrase_length = strlen(config.passphrase);
	config.ap_auth_type = WIFI_MANAGER_AUTH_WPA2_PSK;
	config.ap_crypto_type = WIFI_MANAGER_CRYPTO_AES;
	while (sem_trywait(&g_connected_sem) == 0) {
	}
	g_connected_result = -1;

	result = wifi_manager_connect_ap(&config);
	if (result == WIFI_MANAGER_ALREADY_CONNECTED) {
		g_connected_result = 0;
		sem_post(&g_connected_sem);
		return 0;
	}
	if (result == WIFI_MANAGER_BUSY) {
		/* A connection attempt is already running; wait for its callback. */
		return 0;
	}
	if (result != WIFI_MANAGER_SUCCESS) {
		printf("[UWB] wifi_manager_connect_ap failed: %d\n", result);
		return -1;
	}
	return 0;
}

int bridge_wifi_wait_connected(int timeout_ms)
{
	int elapsed;

	for (elapsed = 0; elapsed < timeout_ms; elapsed += 100) {
		if (sem_trywait(&g_connected_sem) == 0) {
			return g_connected_result;
		}
		if (errno != EAGAIN && errno != EINTR) {
			return -1;
		}
		usleep(100000);
	}

	printf("[UWB] Wi-Fi connection timeout\n");
	return -1;
}

int bridge_wifi_get_mac(uint8_t *mac)
{
	return netlib_getmacaddr("wlan0", mac);
}

int bridge_wifi_resolve_server_mac(const uint8_t *server_mac, char *ssid, size_t ssid_size)
{
	int elapsed;

	if (__initialize_wifi() < 0 || ssid_size == 0) {
		return -1;
	}
	memcpy(g_scan_mac, server_mac, sizeof(g_scan_mac));
	g_scan_result = -1;
	while (sem_trywait(&g_scan_sem) == 0) {
	}
	if (wifi_manager_scan_ap(NULL) != WIFI_MANAGER_SUCCESS) {
		return -1;
	}
	for (elapsed = 0; elapsed < 5000; elapsed += 100) {
		if (sem_trywait(&g_scan_sem) == 0) {
			if (g_scan_result == 0) {
				snprintf(ssid, ssid_size, "%s", g_scan_ssid);
				return 0;
			}
			return -1;
		}
		usleep(100000);
	}
	return -1;
}
