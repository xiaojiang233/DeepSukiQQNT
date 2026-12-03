#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DS_QQNT_ABI_VERSION 1

typedef struct ds_qqnt_instance* ds_qqnt_handle_t;

// Async event callback invoked when QQNT emits lifecycle, QR PNG, message, notice, or request JSON.
// Note: 'json_utf8' must never contain A2/D2/secret logs; QR payloads delivered here are in-memory only.
typedef void (*ds_qqnt_event_cb)(
    const char* event_type,
    const char* json_utf8,
    void* user_data);

// Async operation completion callback. retcode == 0 indicates success.
typedef void (*ds_qqnt_result_cb)(
    int32_t retcode,
    const char* json_or_error_utf8,
    void* user_data);

uint32_t ds_qqnt_abi_version(void);

// Creates a standalone runtime instance owning an internal EventLoopThread, BotSession, and BotClient.
// config_json may contain: msf_host, msf_port, sign_url, sign_api_key, device_name, protocol ("windows"|"linux"|"macos").
// Returns NULL on invalid config; call ds_qqnt_last_error() on failure.
ds_qqnt_handle_t ds_qqnt_create(
    const char* config_json,
    ds_qqnt_event_cb event_cb,
    void* user_data);

void ds_qqnt_destroy(ds_qqnt_handle_t handle);

int32_t ds_qqnt_start_qr_login(ds_qqnt_handle_t handle);
int32_t ds_qqnt_logout(ds_qqnt_handle_t handle);
int32_t ds_qqnt_is_online(ds_qqnt_handle_t handle);
uint64_t ds_qqnt_get_uin(ds_qqnt_handle_t handle);

int32_t ds_qqnt_send_group_text(
    ds_qqnt_handle_t handle,
    uint64_t group_uin,
    const char* text_utf8,
    ds_qqnt_result_cb cb,
    void* user_data);

int32_t ds_qqnt_send_private_text(
    ds_qqnt_handle_t handle,
    uint64_t user_uin,
    const char* text_utf8,
    ds_qqnt_result_cb cb,
    void* user_data);

// Executes any OneBot 11 action JSON against the internal BotClient.
int32_t ds_qqnt_invoke_onebot11(
    ds_qqnt_handle_t handle,
    const char* action,
    const char* params_json,
    ds_qqnt_result_cb cb,
    void* user_data);

int32_t ds_qqnt_start_onebot11(ds_qqnt_handle_t handle, const char* config_json);
void ds_qqnt_stop_onebot11(ds_qqnt_handle_t handle);

int32_t ds_qqnt_start_milky(ds_qqnt_handle_t handle, const char* config_json);
void ds_qqnt_stop_milky(ds_qqnt_handle_t handle);

const char* ds_qqnt_last_error(ds_qqnt_handle_t handle);

#ifdef __cplusplus
}
#endif
