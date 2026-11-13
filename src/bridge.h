/*
    This file is part of the Arduino_RouterBridge library.

    Copyright (C) Arduino s.r.l. and/or its affiliated companies

    This Source Code Form is subject to the terms of the Mozilla Public
    License, v. 2.0. If a copy of the MPL was not distributed with this
    file, You can obtain one at http://mozilla.org/MPL/2.0/.

*/

#pragma once

#ifndef ROUTER_BRIDGE_H
#define ROUTER_BRIDGE_H

#define RESET_METHOD "$/reset"
#define BIND_METHOD "$/register"
#define GET_VERSION_METHOD "$/version"
#define SET_BUF_METHOD "$/setMaxMsgSize"

//#define BRIDGE_ERROR "$/bridgeLog"

#ifndef UPDATE_THREAD_STACK_SIZE
#define UPDATE_THREAD_STACK_SIZE    4096
#endif

#define UPDATE_THREAD_PRIORITY      5

#define DEFAULT_SERIAL_BAUD         115200
#define BRIDGE_RPC_BUFFER_SIZE      DEFAULT_RPC_BUFFER_SIZE

#ifndef BRIDGE_AUTO_RESYNC
#define BRIDGE_AUTO_RESYNC 1
#endif

#ifndef BRIDGE_TIMEOUT_SUPPORT
#define BRIDGE_TIMEOUT_SUPPORT BRIDGE_AUTO_RESYNC
#endif

#if BRIDGE_TIMEOUT_SUPPORT && !BRIDGE_AUTO_RESYNC
#error "BRIDGE_TIMEOUT_SUPPORT requires BRIDGE_AUTO_RESYNC (a desynced stream would time out every call)."
#endif

#define RPCLITE_TIMEOUT_SUPPORT BRIDGE_TIMEOUT_SUPPORT  // activate timeout support on RPClite

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <Arduino_RPClite.h>

#include <utility>


void updateEntryPoint(void *, void *, void *);

template<typename... Args>
class RpcCall {

    RpcError error;

    void setError(int code, MsgPack::str_t text) {
        k_mutex_lock(&call_mutex, K_FOREVER);
        error.code = code;
        error.traceback = std::move(text);
        k_mutex_unlock(&call_mutex);
    }

public:

    RpcCall(const MsgPack::str_t& m, RPCClient* c, struct k_mutex* rm, struct k_mutex* wm, Args&&... args): method(m), client(c), read_mutex(rm), write_mutex(wm), callback_params(std::forward_as_tuple(std::forward<Args>(args)...)) {
        k_mutex_init(&call_mutex);
        setError(GENERIC_ERR, "This call is not yet executed");
    }

    RpcCall(const RpcCall&) = delete;   // prevents BAD copy eg: auto c = Bridge.call("m", p).timeout(5);

    bool isError() {
        k_mutex_lock(&call_mutex, K_FOREVER);
        const bool out = error.code > NO_ERR;
        k_mutex_unlock(&call_mutex);
        return out;
    }

    int getErrorCode() {
        k_mutex_lock(&call_mutex, K_FOREVER);
        const int out = error.code;
        k_mutex_unlock(&call_mutex);
        return out;
    }

    MsgPack::str_t getErrorMessage() {
        k_mutex_lock(&call_mutex, K_FOREVER);
        MsgPack::str_t out = error.traceback;
        k_mutex_unlock(&call_mutex);
        return out;
    }

    RpcCall& timeout(uint32_t ms) {
#if BRIDGE_TIMEOUT_SUPPORT
        timeout_ms = ms;
#else
        (void)ms;
#endif
        return *this;
    }

    template<typename RType> bool result(RType& result) {

        if (!atomic_cas(&_executed, 0, 1)) {
            setError(GENERIC_ERR, "This call is no longer available");
            return false;
        }

        // the deadline covers registration, send and wait
        const unsigned long start = millis();
        auto expired = [&]() { return timeout_ms && (millis() - start >= timeout_ms); };

        while (k_mutex_lock(read_mutex, K_MSEC(10)) != 0) {
            if (expired()) { setError(TIMEOUT_ERR, "RPC call timed out"); return false; }
            k_yield();
        }
        const uint32_t id = client->alloc_id();
        const bool registered = client->set_pending_id(id);
        k_mutex_unlock(read_mutex);

        if (!registered) {
            setError(GENERIC_ERR, "Too many pending calls");
            return false;
        }
        msg_id_wait = id;

        bool sent = false, timed_out = false;
        while (true) {
            if (expired()) { timed_out = true; break; }
            if (k_mutex_lock(write_mutex, K_MSEC(10)) == 0) {
                sent = std::apply([&](const auto&... elems) {
                    return client->send_rpc_with_id(method, id, elems...);
                }, callback_params);
                k_mutex_unlock(write_mutex);
                break;
            }
            k_yield();
        }
        if (!sent) {
            cancelPending(id);
            if (timed_out) setError(TIMEOUT_ERR, "RPC call timed out");
            else           setError(GENERIC_ERR, "Failed to send RPC call");
            return false;
        }

        while (true) {
            if (k_mutex_lock(read_mutex, K_MSEC(10)) == 0) {
                RpcError temp_err;
                if (client->get_response(id, result, temp_err)) {
                    k_mutex_unlock(read_mutex);
                    setError(temp_err.code, temp_err.traceback);
                    break;
                }
                if (expired()) {
                    // Same read-mutex hold as the get_response above: nothing for `id`
                    // can be queued, so cancelling cannot leave a stale response behind.
                    client->cancel(id);
                    k_mutex_unlock(read_mutex);
                    setError(TIMEOUT_ERR, "RPC call timed out");
                    break;
                }
                k_mutex_unlock(read_mutex);
                k_msleep(1);
            } else {
                k_yield();
            }
        }

        return !isError();
    }

    bool result() {
        MsgPack::object::nil_t nil;
        return result(nil);
    }

    ~RpcCall(){
        result();
    }

    operator bool() {
        return result();
    }

private:

    void cancelPending(uint32_t id) {
        while (k_mutex_lock(read_mutex, K_MSEC(10)) != 0) k_yield();
        client->cancel(id);
        k_mutex_unlock(read_mutex);
    }

    uint32_t msg_id_wait{};
    atomic_t _executed = ATOMIC_INIT(0);;

    MsgPack::str_t method;
    RPCClient* client;
    struct k_mutex* read_mutex;
    struct k_mutex* write_mutex;
    struct k_mutex call_mutex{};
    uint32_t timeout_ms;
    std::tuple<Args...> callback_params;
};

class BridgeClass {

    RPCClient* client = nullptr;
    RPCServer* server = nullptr;
    HardwareSerial* serial_ptr = nullptr;
    ITransport* transport = nullptr;

    struct k_mutex read_mutex{};
    struct k_mutex write_mutex{};
    struct k_mutex bridge_mutex{};

    k_tid_t upd_tid{};
    k_thread_stack_t *upd_stack_area{};
    struct k_thread upd_thread_data{};

    bool started = false;

public:

    explicit BridgeClass(HardwareSerial& serial) {
        serial_ptr = &serial;
    }

    operator bool() {
        return is_started();
    }

    bool is_started() {
        k_mutex_lock(&bridge_mutex, K_FOREVER);
        bool out = started;
        k_mutex_unlock(&bridge_mutex);
        return out;
    }

    // Initialize the bridge
    bool begin(unsigned long baud=DEFAULT_SERIAL_BAUD);

    bool getRouterVersion(MsgPack::str_t& version);

    template<typename F>
    bool provide(const MsgPack::str_t& name, F&& func) {
        k_mutex_lock(&bridge_mutex, K_FOREVER);
        bool res;
        bool out = call(BIND_METHOD, name).result(res) && res && server->bind(name, func);
        k_mutex_unlock(&bridge_mutex);
        return out;
    }

    template<typename F>
    bool provide_safe(const MsgPack::str_t& name, F&& func) {
        k_mutex_lock(&bridge_mutex, K_FOREVER);
        bool res;
        bool out = call(BIND_METHOD, name).result(res) && res && server->bind(name, func, "__safe__");
        k_mutex_unlock(&bridge_mutex);
        return out;
    }

    void update();

    template<typename... Args>
    RpcCall<Args...> call(const MsgPack::str_t& method, Args&&... args) {
       return RpcCall<Args...>(method, client, &read_mutex, &write_mutex, std::forward<Args>(args)...);
    }

    template<typename... Args>
    void notify(const MsgPack::str_t method, Args&&... args)  {
        while (true) {
            if (k_mutex_lock(&write_mutex, K_MSEC(10)) == 0) {
                client->notify(method, std::forward<Args>(args)...);
                k_mutex_unlock(&write_mutex);
                break;
            }
            k_yield();
        }
    }

private:

    void update_safe();

    friend class BridgeClassUpdater;

};

extern BridgeClass Bridge;

class BridgeClassUpdater {
public:
    static void safeUpdate(BridgeClass* bridge) {
        if (*bridge) {
            bridge->update_safe();
        }
    }

private:
    BridgeClassUpdater() = delete; // prevents instantiation
};

#endif // ROUTER_BRIDGE_H
