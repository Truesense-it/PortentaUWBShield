// SPDX-License-Identifier: MIT
// Copyright (c) 2025 Truesense Srl


#ifndef NEARBYSESSIONMANAGER_HPP
#define NEARBYSESSIONMANAGER_HPP

#include <ArduinoBLE.h>
#include <Arduino_FreeRTOS.h>
#include "UWBSessionManager.hpp"
#include "NearbySession.hpp"
#include "hal/uwb_hal.hpp"

class NearbySessionManager : public UWBSessionManager_ {
public:
    NearbySessionManager();

    /**
     * @brief setup the callback for when a BLE connection happens
     * 
     * @param connectHandler 
     */
    void onConnect(BLEDeviceEventHandler connectHandler);
    /**
     * @brief setup the callback for when a phone disconnects from BLE
     * 
     * @param disconnectHandler 
     */
    void onDisconnect(BLEDeviceEventHandler disconnectHandler);
    /**
     * @brief callback for when a UWB session starts
     * 
     * @param sessionStopHandler 
     */
    void onSessionStop(BLEDeviceEventHandler sessionStopHandler);

    /**
     * @brief callback for when a UWB session stops
     * 
     * @param sessionStartHandler 
     */
    void onSessionStart(BLEDeviceEventHandler sessionStartHandler);

    /**
     * @brief internal method to handle a situation where the UWB session is being stopped
     * 
     * @param bleDev 
     * @return true 
     * @return false 
     */
    bool handleStopSession(BLEDevice bleDev);

    /**
     * @brief internal method that handles the incoming commands sent by the phone
     * 
     * @param bleDev 
     * @param data 
     * @param length number of bytes received in data
     */
    void handleTLV(BLEDevice bleDev, uint8_t *data, int length);

    /**
     * @brief start the BLE manager
     * 
     * @param deviceName BLE device name
     */
    void begin(const char* deviceName);

    /**
     * @brief poll the BLE stack
     * 
     * Call poll() often, for example every few milliseconds from loop().
     * The Portenta C33 needs its Wi-Fi/Bluetooth antenna connected for
     * Bluetooth to work.
     */
    void poll(void);

    /**
     * @brief find a session by BLEDevice
     * 
     * @param dev 
     * @return NearbySession& 
     */
    NearbySession &find(BLEDevice dev) override;

    /**
     * @brief add a session
     * 
     * @param sess 
     * @return true 
     * @return false 
     */
    bool addSession(NearbySession &sess);
    
    /// Buffer size for findBySessionHandle(): "xx:xx:xx:xx:xx:xx" plus the NUL.
    static const size_t kBleAddressLength = 18;

    /**
     * @brief find which phone a UWB session handle belongs to, for example to
     * tell which phone a ranging notification came from
     *
     * Safe to call from the ranging callback, which runs on the UWB stack's own
     * task: it never blocks and does not allocate. The phone's BLE address is
     * copied into the caller's buffer while the session list is locked, so it
     * stays valid even if the phone disconnects right afterwards.
     *
     * @param sessionHandle the handle from UWBRangingData::sessionHandle()
     * @param bleAddress caller buffer, at least kBleAddressLength bytes
     * @param bleAddressSize size of that buffer
     * @return true if a phone has this handle (address copied); false if not,
     * or if the session list is being changed at that moment (buffer set to "")
     */
    bool findBySessionHandle(uint32_t sessionHandle, char *bleAddress, size_t bleAddressSize);

    /**
     * @brief Get the singleton object
     * 
     * @return NearbySessionManager& 
     */
    static NearbySessionManager& instance();

    

private:
    
    NearbySessionManager(NearbySessionManager const &) = delete;
    void operator=(NearbySessionManager const &) = delete;

    NearbySession emptySession;

    /**
     * @brief callbacks
     * 
     */
    BLEDeviceEventHandler clientConnectionHandler;
    BLEDeviceEventHandler clientDisconnectionHandler;
    BLEDeviceEventHandler sessionStoppedHandler;
    BLEDeviceEventHandler sessionStartedHandler;

    /**
     * @brief BLE services and characteristics according to the spec
     * 
     */
    BLEService nearbyService; //("48FE3E40-0817-4BB2-8633-3073689C2DBA"); // create service
    BLECharacteristic accessoryConfigDataChar; //("95E8D9D5-D8EF-4721-9A4E-807375F53328", BLERead, 128);
    BLEService configService; //("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    BLECharacteristic rxCharacteristic; //("6E400002-B5A3-F393-E0A9-E50E24DCCA9E", BLEWrite | BLEWriteWithoutResponse, 128);
    BLECharacteristic txCharacteristic; //("6E400003-B5A3-F393-E0A9-E50E24DCCA9E", BLENotify, 128);

    /**
     * @brief inner BLE callbacks
     * 
     * @param central 
     */
    static void blePeripheralConnectHandler(BLEDevice central);
    static void blePeripheralDisconnectHandler(BLEDevice central);
    static void rxCharacteristicWritten(BLEDevice central, BLECharacteristic characteristic);

    bool bleInitialized = false;

    // Multi-phone support (same design as StellaUWB 1.0.3).
    uint16_t txValueHandle = 0;          // ATT value handle of txCharacteristic
    bool cleanupInProgress = false;      // a teardown is settling: connects are refused
    unsigned long advertisingResumeAt = 0;
    static const unsigned long kReconnectSettleMs = 1500;

    void restartAdvertising();
    void pauseAdvertisingForCleanup(unsigned long settleMs);
    void resumeAdvertisingIfReady();
    void notifySessionStarted(BLEDevice dev);
    bool notifyTx(BLEDevice peer, const uint8_t *data, int length);
    bool deleteSessionByDevice(BLEDevice dev);

    // Guards sessions[] and numSessions. The BLE callbacks change the list on
    // the loop task, while a ranging callback on the UWB stack's task may read
    // it (findBySessionHandle). Created in begin(), once the scheduler runs;
    // until then lock and unlock do nothing. Never held across UCI calls
    // (handleStopSession, handleTLV), so the ranging task is never held up.
    // Same design as StellaUWB 9e5792a, NearbySessionManager.cpp:20-53, with a
    // FreeRTOS binary semaphore in place of the mutex (configUSE_MUTEXES is 0).
    SemaphoreHandle_t sessionMutex = NULL;
    static const uint32_t kSessionLockTimeoutMs = 50;
    // BLE address of sessions[i], kept in step with sessions[] under the lock,
    // so findBySessionHandle() can copy it without building a String.
    char sessionAddr[maxSessions][kBleAddressLength] = {};
    bool lockSessions();     // bounded wait, loop-task callers
    bool tryLockSessions();  // no wait, ranging-task caller
    void unlockSessions();
private:
    SemaphoreHandle_t sess_sem = NULL;
    #define SEMAPHORE_CREATE()  { if (sess_sem == NULL) { sess_sem = xSemaphoreCreateBinary(); xSemaphoreGive(sess_sem); } }
    #define SEMAPHORE_TAKE()    { if (inISR()) { xSemaphoreTakeFromISR(sess_sem, &pxHigherPriorityTaskWoken); } else { xSemaphoreTake(sess_sem, 100);} }
    #define SEMAPHORE_GIVE()    { if (inISR()) { xSemaphoreGiveFromISR(sess_sem, &pxHigherPriorityTaskWoken); } else { xSemaphoreGive(sess_sem);} }
    BaseType_t pxHigherPriorityTaskWoken;
    static int inISR(void)
    {
        return (SCB->ICSR & SCB_ICSR_VECTACTIVE_Msk) != 0 ;
    }
};

extern NearbySessionManager &UWBNearbySessionManager;

#endif