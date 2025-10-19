/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/** @file
 *  @brief 信道探测反射器与测距响应器示例
 *  
 *  本示例实现了一个蓝牙低功耗信道探测(Channel Sounding)反射器，
 *  用于与发起器设备进行精确的距离测量。
 */

#include <zephyr/types.h>
#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/bluetooth/cs.h>
#include <bluetooth/services/ras.h>

#include <dk_buttons_and_leds.h>

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(app_main, LOG_LEVEL_INF);

/* 连接状态指示LED */
#define CON_STATUS_LED DK_LED1

/* 最大发射功率(dBm) */
#define MAX_TX_POWER_DBM 8

/* 连接信号量，用于同步连接状态 */
static K_SEM_DEFINE(sem_connected, 0, 1);

/* 当前蓝牙连接句柄 */
static struct bt_conn *connection;

/* 蓝牙广播数据配置 */
static const struct bt_data ad[] = {
	/* 设备标志：通用可发现，不支持BR/EDR */
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	/* 测距服务UUID */
	BT_DATA_BYTES(BT_DATA_UUID16_ALL, BT_UUID_16_ENCODE(BT_UUID_RANGING_SERVICE_VAL)),
	/* 设备名称 */
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

/**
 * @brief 蓝牙连接建立回调函数
 * 
 * @param conn 连接句柄
 * @param err 错误码，0表示成功
 */
static void connected_cb(struct bt_conn *conn, uint8_t err)
{
	char addr[BT_ADDR_LE_STR_LEN];

	/* 获取对端设备地址并转换为字符串 */
	(void)bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	
	if (err) {
		LOG_ERR("连接失败，设备地址: %s，错误码: 0x%02X", addr, err);
		bt_conn_unref(conn);
		connection = NULL;
		return;
	}

	LOG_INF("成功连接到设备: %s", addr);

	/* 保存连接句柄并增加引用计数 */
	connection = bt_conn_ref(conn);

	/* 释放连接信号量，通知主循环连接已建立 */
	k_sem_give(&sem_connected);

	/* 点亮连接状态LED */
	dk_set_led_on(CON_STATUS_LED);
}

/**
 * @brief 蓝牙连接断开回调函数
 * 
 * @param conn 连接句柄
 * @param reason 断开原因码
 */
static void disconnected_cb(struct bt_conn *conn, uint8_t reason)
{
	LOG_INF("连接已断开，原因码: 0x%02X", reason);

	/* 释放连接句柄引用 */
	if (connection) {
		bt_conn_unref(connection);
		connection = NULL;
	}

	/* 关闭连接状态LED */
	dk_set_led_off(CON_STATUS_LED);

	/* 执行冷重启以重新开始广播 */
	LOG_INF("系统即将重启以重新开始广播...");
	sys_reboot(SYS_REBOOT_COLD);
}

/**
 * @brief 信道探测能力交换完成回调函数
 * 
 * @param conn 连接句柄
 * @param status HCI状态码
 * @param params 远端设备能力参数
 */
static void remote_capabilities_cb(struct bt_conn *conn,
				   uint8_t status,
				   struct bt_conn_le_cs_capabilities *params)
{
	ARG_UNUSED(conn);
	ARG_UNUSED(params);

	if (status == BT_HCI_ERR_SUCCESS) {
		LOG_INF("信道探测能力交换完成");
	} else {
		LOG_WRN("信道探测能力交换失败，HCI状态码: 0x%02x", status);
	}
}

/**
 * @brief 信道探测配置创建完成回调函数
 * 
 * @param conn 连接句柄
 * @param status HCI状态码
 * @param config 配置参数
 */
static void config_create_cb(struct bt_conn *conn,
			      uint8_t status,
			      struct bt_conn_le_cs_config *config)
{
	ARG_UNUSED(conn);

	if (status == BT_HCI_ERR_SUCCESS) {
		LOG_INF("信道探测配置创建完成，配置ID: %d", config->id);
	} else {
		LOG_WRN("信道探测配置创建失败，HCI状态码: 0x%02x", status);
	}
}

/**
 * @brief 信道探测安全功能启用完成回调函数
 * 
 * @param conn 连接句柄
 * @param status HCI状态码
 */
static void security_enable_cb(struct bt_conn *conn, uint8_t status)
{
	ARG_UNUSED(conn);

	if (status == BT_HCI_ERR_SUCCESS) {
		LOG_INF("信道探测安全功能已启用");
	} else {
		LOG_WRN("信道探测安全功能启用失败，HCI状态码: 0x%02x", status);
	}
}

/**
 * @brief 信道探测过程启用完成回调函数
 * 
 * @param conn 连接句柄
 * @param status HCI状态码
 * @param params 过程启用参数
 */
static void procedure_enable_cb(struct bt_conn *conn,
				uint8_t status,
				struct bt_conn_le_cs_procedure_enable_complete *params)
{
	ARG_UNUSED(conn);

	if (status == BT_HCI_ERR_SUCCESS) {
		if (params->state == 1) {
			LOG_INF("信道探测过程已启用");
		} else {
			LOG_INF("信道探测过程已禁用");
		}
	} else {
		LOG_WRN("信道探测过程启用失败，HCI状态码: 0x%02x", status);
	}
}

/* 蓝牙连接回调函数结构体定义 */
BT_CONN_CB_DEFINE(conn_cb) = {
	.connected = connected_cb,                                    /* 连接建立回调 */
	.disconnected = disconnected_cb,                              /* 连接断开回调 */
	.le_cs_read_remote_capabilities_complete = remote_capabilities_cb,  /* 能力交换完成回调 */
	.le_cs_config_complete = config_create_cb,                    /* 配置创建完成回调 */
	.le_cs_security_enable_complete = security_enable_cb,         /* 安全功能启用完成回调 */
	.le_cs_procedure_enable_complete = procedure_enable_cb,       /* 过程启用完成回调 */
};

/**
 * @brief 配置信道探测默认设置
 * 
 * @param conn 连接句柄
 * @return 0 成功，负值表示错误
 */
static int configure_cs_settings(struct bt_conn *conn)
{
	/* 信道探测默认设置配置 */
	const struct bt_le_cs_set_default_settings_param default_settings = {
		.enable_initiator_role = false,                           /* 禁用发起器角色 */
		.enable_reflector_role = true,                            /* 启用反射器角色 */
		.cs_sync_antenna_selection = BT_LE_CS_ANTENNA_SELECTION_OPT_REPETITIVE,  /* 重复天线选择 */
		.max_tx_power = MAX_TX_POWER_DBM,                         /* 最大发射功率 */
	};

	int err = bt_le_cs_set_default_settings(conn, &default_settings);
	if (err) {
		LOG_ERR("配置信道探测默认设置失败，错误码: %d", err);
		return err;
	}

	LOG_INF("信道探测默认设置配置成功");
	return 0;
}

/**
 * @brief 初始化硬件和蓝牙栈
 * 
 * @return 0 成功，负值表示错误
 */
static int initialize_system(void)
{
	int err;

	LOG_INF("初始化LED控制器...");
	err = dk_leds_init();
	if (err) {
		LOG_ERR("LED初始化失败，错误码: %d", err);
		return err;
	}

	LOG_INF("初始化蓝牙栈...");
	err = bt_enable(NULL);
	if (err) {
		LOG_ERR("蓝牙初始化失败，错误码: %d", err);
		return err;
	}

	LOG_INF("蓝牙栈初始化成功");
	return 0;
}

/**
 * @brief 开始蓝牙广播
 * 
 * @return 0 成功，负值表示错误
 */
static int start_advertising(void)
{
	int err = bt_le_adv_start(BT_LE_ADV_CONN_FAST_2, ad, ARRAY_SIZE(ad), NULL, 0);
	if (err) {
		LOG_ERR("开始广播失败，错误码: %d", err);
		return err;
	}

	LOG_INF("蓝牙广播已开始，等待连接...");
	return 0;
}

/**
 * @brief 主函数 - 信道探测反射器应用程序入口点
 * 
 * 该函数执行以下操作：
 * 1. 初始化系统硬件和蓝牙栈
 * 2. 开始蓝牙广播
 * 3. 等待设备连接
 * 4. 配置信道探测设置
 * 5. 处理连接生命周期
 * 
 * @return 程序退出码
 */
int main(void)
{
	int err;

	LOG_INF("=== 启动信道探测反射器示例应用 ===");

	/* 初始化系统 */
	err = initialize_system();
	if (err) {
		LOG_ERR("系统初始化失败，程序退出");
		return err;
	}

	/* 开始广播 */
	err = start_advertising();
	if (err) {
		LOG_ERR("广播启动失败，程序退出");
		return err;
	}

	/* 主循环：等待连接并配置信道探测 */
	while (true) {
		LOG_INF("等待设备连接...");
		
		/* 等待连接建立 */
		k_sem_take(&sem_connected, K_FOREVER);
		
		LOG_INF("设备已连接，开始配置信道探测设置");
		
		/* 配置信道探测默认设置 */
		if (connection) {
			err = configure_cs_settings(connection);
			if (err) {
				LOG_WRN("信道探测配置失败，但继续运行");
			}
		} else {
			LOG_ERR("连接句柄无效");
		}
	}

	/* 正常情况下不会到达这里 */
	LOG_INF("程序正常退出");
	return 0;
}
