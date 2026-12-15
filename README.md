Arduino_RouterBridge is a zephyr RTOS multithreading wrapper of [RPClite](https://github.com/arduino-libraries/Arduino_RPClite), designed for Arduino UNO Q boards.

## The Bridge object ##

By including `Arduino_RouterBridge.h` the user gains access to a `Bridge` singleton object that can be used as an RPC
client/server to execute and serve RPCs to/from a CPU Host running an [rpclib](http://rpclib.net/spec/) compatible Router.

- The `Bridge` object is defined over an UART port routed by the zephyr core, falling back to Serial1 if the core does not provide it
- The `Bridge.call` method is non-blocking and returns an RpcCall async object
- `RpcCall` class implements a blocking `.result` method that waits for the RPC response and returns true if the RPC returned with no errors
- `RpcCall.result` writes the return value of the remote call to the provided reference parameter. The result can be retrieved *exactly once*; subsequent calls to `.result` return an error.
- The `Bridge` can provide callbacks to incoming RPC requests both in a thread-unsafe and thread-safe fashion (by means of `BridgeClass::provide` and `BridgeClass::provide_safe`)
- Thread-safe methods execution is granted in the main loop thread where `update_safe` is called. By design, users cannot access `.update_safe()` freely
- Thread-unsafe methods are served in an update callback, whose execution is granted in a separate thread. Nonetheless, users can access `.update()` freely with caution


```cpp
#include <Arduino_RouterBridge.h>

bool set_led(bool state) {
    digitalWrite(LED_BUILTIN, state);
    return state;
}

String greet() {
    return String("Hello Friend");
}

void setup() {

    Bridge.begin();
    Monitor.begin(115200);

    pinMode(LED_BUILTIN, OUTPUT);

    Bridge.provide("set_led", set_led);
    Bridge.provide_safe("greet", greet);
}

void loop() {
    float sum;

    // CALL EXAMPLES

    // Standard chained call: Bridge.call("method", params...).result(res)
    if (!Bridge.call("add", 1.0, 2.0).result(sum)) {
        Monitor.println("Error calling method: add");
    };

    // Async call
    RpcCall async_rpc = Bridge.call("add", 3.0, 4.5);
    if (!async_rpc.result(sum)) {
        Monitor.println("Error calling method: add");
        Monitor.print("Error code: ");
        Monitor.println(async_rpc.getErrorCode());
        Monitor.print("Error message: ");
        Monitor.println(async_rpc.getErrorMessage());
    }

    // Implicit boolean cast. Use with caution as in this case the call is indeed
    // executed expecting a fallback nil result (MsgPack::object::nil_t)
    if (!Bridge.call("send_greeting", "Hello Friend")) {
        Monitor.println("Error calling method: send_greeting");
    };

    // Please use notify when no result (None, null, void, nil etc.) is expected from the opposite side
    // the following is executed immediately
    Bridge.notify("signal", 200);
}
```

### Callback Error management
Starting from RPClite 0.4.0 the Bridge callbacks can handle error responses. The following example shows how to handle errors in a callback. Note that the other end will receive the unwrapped type in case of success.

```cpp
#define MY_ERR_CODE 0xAA

RpcResponseWrapper<float> divide(float a, float b) {
    RpcResponseWrapper<float> response;
    if (b == 0){
        return response.throw_err(MY_ERR_CODE, "Cannot divide by zero");
    }
    response.output = a / b;
    return response;    // The other end will receive a float
}

void setup() {
    Bridge.begin();
    Monitor.begin(115200);
    Bridge.provide("divide", divide);
}

void loop() {delay(1);}
```

### Timeouts
Bridge call timeout is supported. Users can set an outgoing RPC call timeout in milliseconds.
```cpp
// either
Result res;
bool ok = Bridge.call("method", param).timeout(1000).result(res);

// or
auto call_obj = Bridge.call("method", param);
call_obj.timeout(1000);
call_obj.result(res);
```

**⚠️ Warning**

> Calling `Bridge.call` from within an RPC callback may cause an MCU–MPU IPC deadlock.