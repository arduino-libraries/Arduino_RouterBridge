/*
    This file is part of the Arduino_RouterBridge library.

    Copyright (C) Arduino s.r.l. and/or its affiliated companies

    This Source Code Form is subject to the terms of the Mozilla Public
    License, v. 2.0. If a copy of the MPL was not distributed with this
    file, You can obtain one at http://mozilla.org/MPL/2.0/.

*/
#pragma once
#include <functional>

constexpr int MAX_BRICK = 10;
class BrickBase {
  public:
    virtual void setup() = 0;
    virtual void loop() = 0;
};

class BridgeWrapper {
  public:
    static void registerCallbacks(std::function<void()> _setup, std::function<void()> _loop) {
      if (_setup != nullptr) {
          if (_insertedSetup < MAX_BRICK) {
            setups[_insertedSetup] = _setup;
            _insertedSetup++;
          }
      }
      if (_loop != nullptr) {
        if (_insertedLoop < MAX_BRICK) {
            loops[_insertedLoop] = _loop;
            _insertedLoop++;
          }
      }
    }

    static void setup() {
      Bridge.begin();
      for (int i = 0; i < _insertedSetup; i++) {
        if (setups[i] != nullptr) {
          setups[i]();
        }
      }
    }

    static void loop() {
      for (int i = 0; i < _insertedLoop; i++) {
        if (loops[i] != nullptr) {
          loops[i]();
        }
      }
    }
    BridgeWrapper() {
    }
  private:
    static inline std::function<void()> setups[MAX_BRICK];
    static inline uint8_t _insertedSetup = 0;
    static inline std::function<void()> loops[MAX_BRICK];
    static inline uint8_t _insertedLoop = 0;
};

