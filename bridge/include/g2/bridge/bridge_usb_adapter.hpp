// Adapts a localhost BridgeLink (client of BridgeServer) into a raw Nord G2
// VirtualUsbDevicePort so an external USB host (such as G2Tablet in the iPad
// Simulator speaking raw Bulk-OUT / 16-byte Interrupt-IN / ISP1181 ZLP + Bulk-IN
// packets) can stay simultaneously connected alongside G2-extended's own
// desktop SynthSync without parking or disconnecting the desktop editor.
#pragma once

#include "g2/bridge/bridge_link.hpp"
#include "g2/bridge/virtual_usb.hpp"

#include <memory>

namespace g2::bridge {

class BridgeUsbAdapter {
public:
    explicit BridgeUsbAdapter(BridgeLink::Options bridgeOptions, bool injectIsp1181Zlps = true);
    ~BridgeUsbAdapter();
    BridgeUsbAdapter(const BridgeUsbAdapter&) = delete;
    BridgeUsbAdapter& operator=(const BridgeUsbAdapter&) = delete;

    // Pumps the underlying BridgeLink and flushes queued USB <-> Bridge mutations.
    // Call regularly (e.g. 100 Hz) on the owner's thread.
    void tick();

    bool synced() const;

    // Thread-safe VirtualUsbDevicePort callable from VirtualUsbServer's worker thread.
    VirtualUsbDevicePort devicePort();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace g2::bridge
