// SPDX-License-Identifier: MIT
// Copyright (c) 2025 Truesense Srl

#include "UWBAppParamList.hpp"
#include "NearbySessionManager.hpp"
#include "NearbyBlePeerNotify.hpp"

NearbySessionManager::NearbySessionManager() {
    numSessions = 0;
    SEMAPHORE_CREATE();
}

// Bounded wait for the session-list lock. Returns true if the caller holds it
// and must call unlockSessions(). Before begin() there is no mutex and nothing
// runs concurrently, so it returns false.
bool NearbySessionManager::lockSessions()
{
    if (sessionMutex == NULL)
        return false;
    if (xSemaphoreTake(sessionMutex, pdMS_TO_TICKS(kSessionLockTimeoutMs)) != pdTRUE)
    {
        UWBHAL.Log_E("session list lock timeout (%lums), proceeding unguarded",
                     (unsigned long)kSessionLockTimeoutMs);
        return false;
    }
    return true;
}

// No-wait lock for the ranging task.
bool NearbySessionManager::tryLockSessions()
{
    if (sessionMutex == NULL)
        return false;
    return xSemaphoreTake(sessionMutex, 0) == pdTRUE;
}

void NearbySessionManager::unlockSessions()
{
    if (sessionMutex != NULL)
        xSemaphoreGive(sessionMutex);
}

// Send a reply to the phone that asked for it. With one phone connected,
// writeValue() reaches only that phone. With more, writeValue() would notify
// every subscribed phone, so the notification is sent on this phone's own
// connection instead. A dropped notification is logged.
bool NearbySessionManager::notifyTx(BLEDevice peer, const uint8_t *data, int length)
{
    if (txValueHandle == 0)
        txValueHandle = nearbyBleValueHandle(txCharacteristic);

    bool ok;
    if (numSessions > 1)
        ok = nearbyBleNotifyPeer(peer, txValueHandle, data, length);
    else
        ok = txCharacteristic.writeValue(data, length) > 0;

    if (!ok)
        UWBHAL.Log_E("notifyTx failed peer=%s len=%d phones=%d",
                     peer.address().c_str(), length, numSessions);
    return ok;
}

// ArduinoBLE stops advertising when a phone connects, so it is restarted here
// to let more phones connect. Skipped while a teardown is settling.
void NearbySessionManager::restartAdvertising()
{
    if (cleanupInProgress)
        return;
    BLE.setConnectable(true);
    BLE.advertise();
}

// Advertising is paused while a phone's session is torn down, and turned back
// on by resumeAdvertisingIfReady() (called from poll()) after settleMs.
void NearbySessionManager::pauseAdvertisingForCleanup(unsigned long settleMs)
{
    cleanupInProgress = true;
    advertisingResumeAt = millis() + settleMs;
    BLE.setConnectable(false);
    BLE.stopAdvertise();
    UWBHAL.Log_D("BLE advertising paused for UWB cleanup (%lu ms)", settleMs);
}

void NearbySessionManager::resumeAdvertisingIfReady()
{
    if (!cleanupInProgress)
        return;
    if ((long)(millis() - advertisingResumeAt) < 0)
        return;

    cleanupInProgress = false;
    if (numSessions < maxSessions)
    {
        BLE.setConnectable(true);
        BLE.advertise();
        UWBHAL.Log_D("BLE advertising resumed after cleanup");
    }
}

void NearbySessionManager::notifySessionStarted(BLEDevice dev)
{
    if (sessionStartedHandler != nullptr)
        sessionStartedHandler(dev);
}

void NearbySessionManager::blePeripheralConnectHandler(BLEDevice central)
{
    NearbySessionManager &mgr = NearbySessionManager::instance();

    // A phone connecting while another phone's session is being torn down
    // would send UCI commands in the middle of it; refuse it, it can retry
    // once the settle window has closed.
    if (mgr.cleanupInProgress)
    {
        UWBHAL.Log_W("Rejecting BLE connect during UWB cleanup");
        central.disconnect();
        return;
    }

    NearbySession newSession(central);
    if (!mgr.addSession(newSession))
    {
        UWBHAL.Log_W("addSession failed (duplicate or max sessions)");
        return;
    }

    if (mgr.clientConnectionHandler)
        mgr.clientConnectionHandler(central);

    // Restart advertising so more phones can connect.
    if (mgr.numSessions < maxSessions)
        mgr.restartAdvertising();
}

void NearbySessionManager::onConnect(BLEDeviceEventHandler connectHandler)
{
    clientConnectionHandler = connectHandler;
}

void NearbySessionManager::onDisconnect(BLEDeviceEventHandler disconnectHandler)
{
    clientDisconnectionHandler = disconnectHandler;
}

void NearbySessionManager::onSessionStop(BLEDeviceEventHandler sessionStopHandler)
{
    sessionStoppedHandler = sessionStopHandler;
}

void NearbySessionManager::onSessionStart(BLEDeviceEventHandler sessionStartHandler)
{
    sessionStartedHandler = sessionStartHandler;
}

void NearbySessionManager::blePeripheralDisconnectHandler(BLEDevice central)
{
    NearbySessionManager &mgr = NearbySessionManager::instance();
    NearbySession &sess = mgr.find(central);

    // No new connections while this phone's UWB session is torn down.
    mgr.pauseAdvertisingForCleanup(kReconnectSettleMs);

    // Stop and deinitialise this phone's session on the chip, then remove it
    // from the list by BLE address (Nearby sessions all have session ID 0).
    if (sess.bleAddress() == central.address() && sess.sessionState() != notCreated)
        mgr.handleStopSession(central);

    mgr.deleteSessionByDevice(central);

    // Arm the settle window again now that the teardown has finished, so a slow
    // teardown does not use it up. handleStopSession() always returns, so
    // resumeAdvertisingIfReady() always turns advertising back on later.
    mgr.advertisingResumeAt = millis() + kReconnectSettleMs;

    if (mgr.clientDisconnectionHandler)
        mgr.clientDisconnectionHandler(central);
}

void NearbySessionManager::rxCharacteristicWritten(BLEDevice central, BLECharacteristic characteristic)
{

    NearbySessionManager::instance().handleTLV(central, (uint8_t *)characteristic.value(), characteristic.valueLength());
}

// Stop, then deinitialise, the phone's UWB session. Each step gets its own
// time budget and at most kMaxStopRetries attempts, so a slow stop() cannot
// use up the time deInit() needs. UWB_CMD_TIMEOUT is 2000 ms, so a budget of
// 400 ms means one blocking attempt per step; the budget is checked between
// UCI calls and cannot interrupt one in flight.
bool NearbySessionManager::handleStopSession(BLEDevice bleDev)
{
    bool status = true;
    uwb::Status operation = uwb::Status::SUCCESS;
    NearbySession &nearbySession = NearbySessionManager::instance().find(bleDev);

    const unsigned long kStopBudgetMs = 400;
    const int kMaxStopRetries = 3;
    unsigned long stateDeadline = millis() + kStopBudgetMs;
    int attempts = 0;
    // Set once the Started branch has stopped the session in this call, so the
    // notStarted branch does not send a second stop.
    bool alreadyStopped = false;

    SEMAPHORE_TAKE();
    while (nearbySession.sessionState() != notCreated)
    {
        if ((long)(millis() - stateDeadline) >= 0)
        {
            UWBHAL.Log_E("teardown budget %lums exceeded state=%d lastStatus=%d, forcing notCreated",
                         kStopBudgetMs, nearbySession.sessionState(), (int)operation);
            nearbySession.sessionState(notCreated);
            status = false;
            break;
        }

        switch (nearbySession.sessionState())
        {
        case notStarted:
            UWBHAL.Log_D("Deleting session: %04X", nearbySession.sessionHandle());
            if (!alreadyStopped)
                nearbySession.stop();
            operation = nearbySession.deInit();

            if (operation == uwb::Status::SUCCESS || operation == uwb::Status::SESSION_NOT_EXIST)
            {
                nearbySession.sessionState(notCreated);
                status = true;
                attempts = 0;
            }
            else if (++attempts >= kMaxStopRetries)
            {
                UWBHAL.Log_E("deInit attempt cap (%d) hit, lastStatus=%d, forcing notCreated",
                             kMaxStopRetries, (int)operation);
                nearbySession.sessionState(notCreated);
                status = false;
            }
            else
            {
                status = false;
                delay(50);
            }
            break;
        case Started:
            UWBHAL.Log_D("Stopping session: %04X", nearbySession.sessionHandle());
            operation = nearbySession.stop();
            UWBHAL.Log_D("Stopped session with status: %04X", operation);

            if (operation == uwb::Status::SUCCESS || operation == uwb::Status::SESSION_NOT_EXIST)
            {
                nearbySession.sessionState(notStarted);
                status = true;
                attempts = 0;
                alreadyStopped = true;
                stateDeadline = millis() + kStopBudgetMs; // deInit gets its own budget
            }
            else if (++attempts >= kMaxStopRetries)
            {
                UWBHAL.Log_E("stop attempt cap (%d) hit, lastStatus=%d, forcing notCreated",
                             kMaxStopRetries, (int)operation);
                nearbySession.sessionState(notCreated);
                status = false;
            }
            else
            {
                status = false;
                delay(50);
            }
            break;

        default:
            UWBHAL.Log_E("Stop session wrong state: %d, forcing notCreated", nearbySession.sessionState());
            status = false;
            nearbySession.sessionState(notCreated);
            break;
        }
    }
    SEMAPHORE_GIVE();
    if (sessionStoppedHandler != nullptr)
        sessionStoppedHandler(bleDev);
    return status;
}

void NearbySessionManager::handleTLV(BLEDevice bleDev, uint8_t *data, int length)
{
    uint8_t response;

    if (data == NULL || length < 1)
    {
        UWBHAL.Log_W("handleTLV no data");
        return;
    }
    NearbySession &nearbySession = NearbySessionManager::instance().find(bleDev);

    // find() returns the shared emptySession when the phone is not in the list.
    // Ignore such a phone: a session started on emptySession could never be
    // found or stopped again.
    if (nearbySession.bleAddress() != bleDev.address())
    {
        UWBHAL.Log_W("handleTLV: no session for this phone, ignoring message");
        return;
    }

    switch (data[0])
    {
    case kMsg_ConfigureAndStart:
    {
        // A repeated start for a running session is answered, not restarted.
        if (nearbySession.sessionState() == Started)
        {
            response = kRsp_UwbDidStart;
            notifyTx(bleDev, &response, sizeof(response));
            break;
        }

        // Do not read past the received bytes. Android: startAndroid() reads
        // the message ID + 14 bytes. iOS: startIOS() reads header (5) + the
        // byte at SHAREABLE_DATA_LENGTH_OFFSET, counted from the message ID.
        int needed = 0;
        if (nearbySession.deviceType() == Android)
            needed = 1 + SHAREABLE_DATA_HEADER_LENGTH_ANDROID;
        else if (nearbySession.deviceType() == iOS)
            needed = (length > SHAREABLE_DATA_LENGTH_OFFSET)
                         ? SHAREABLE_DATA_HEADER_LENGTH + data[SHAREABLE_DATA_LENGTH_OFFSET]
                         : SHAREABLE_DATA_LENGTH_OFFSET + 1;
        if (length < needed)
        {
            UWBHAL.Log_E("Configure message too short: %d bytes, need %d, ignored", length, needed);
            break;
        }

        nearbySession.sessionState(notStarted);
        if (nearbySession.deviceType() == Android)
        {
            if (nearbySession.startAndroid(data) == uwb::Status::SUCCESS)
            {
                response = kRsp_UwbDidStart;
                notifyTx(bleDev, &response, sizeof(response));
                notifySessionStarted(bleDev);
            }
            else
            {
                UWBHAL.Log_E("Could not start Android Nearby Session");
            }
        }
        else if (nearbySession.deviceType() == iOS)
        {
            /* Fill-in input structure with device role/type and device mac address*/
            UWBHAL.Log_Array_D("shareable data", data,30);

            if (nearbySession.startIOS(data) == uwb::Status::SUCCESS)
            {
                response = kRsp_UwbDidStart;
                notifyTx(bleDev, &response, sizeof(response));
                notifySessionStarted(bleDev);
                // The accessory configuration characteristic is one value shared
                // by all phones: write it only while one phone is connected.
                if (nearbySession.shouldUpdateAccessory() && numSessions <= 1)
                {
                    const uint8_t tmpData[50] = {0};
                    accessoryConfigDataChar.writeValue(tmpData, 50);//neds to be fixed
                }
            }
            else
            {
                UWBHAL.Log_E("Could not start IOS Nearby Session");
            }
        }
        else
        {
            UWBHAL.Log_E("Unknown platform detected");
        }
    }
    break;

    case kMsg_Initialize_iOS:
    {
        /* Start command received
         * Fill the ConfigData and send it over BLE to the phone application
         */

        if (nearbySession.configIOS() == uwb::Status::SUCCESS)
        {
            uint8_t *BLEmessage_iOS = nearbySession.config();
            for (int jj=0; jj < nearbySession.configLen(); jj++)
            {
                if(BLEmessage_iOS[jj]<0x10)
                    Serial.print("0");
                Serial.print(BLEmessage_iOS[jj], HEX);
            }
            Serial.print("\n");
            if (nearbySession.shouldUpdateAccessory())
            {
                UWBHAL.Log_I(" Following spec: 1.1");
                /* Spec 1.1 required to update GATT server
                Update the GATT server with the same BLEmessage (only removing Response ID that is not part of the original definition) */
                // One value shared by all phones: written only while one phone
                // is connected, so a phone cannot read another phone's data.
                if (numSessions <= 1)
                    accessoryConfigDataChar.writeValue(BLEmessage_iOS + 1, nearbySession.configLen() - 1);
                else
                    UWBHAL.Log_W("Skipping shared accessoryConfigData write (%d phones)", numSessions);

                /* Need to send the exact data over ble */
                notifyTx(bleDev, BLEmessage_iOS, nearbySession.configLen());
            }
            else
            {
                UWBHAL.Log_I(" Following spec 1.0");
                /* Spec 1.0 support, clock drift not sent over BLE. BLE message size must  */
                notifyTx(bleDev, BLEmessage_iOS, nearbySession.configLen());
            }
        }
        else
        {
            // Nothing is sent: a configuration built from failed data would be
            // rejected by iOS.
            UWBHAL.Log_E("iOS config fail, nothing sent");
        }
    }
    break;

    case kMsg_Initialize_Android:
    {

        if (nearbySession.configAndroid() == uwb::Status::SUCCESS)
        {
            uint8_t *BLEmessage_Android = nearbySession.config();

            /* Need to send the exact data from ConfigData  over ble */
            notifyTx(bleDev, BLEmessage_Android, nearbySession.configLen());
        }
        else
            UWBHAL.Log_E("Android config fail");
    }
    break;

    case kMsg_Stop:
        /* Stop command received
         * Stop UWB and send back the response to the phone
         */
        UWBHAL.Log_I("Received stop message");
        if (!NearbySessionManager::instance().handleStopSession(bleDev))
        {
            UWBHAL.Log_E("Stop session failed");
        }
        response = kRsp_UwbDidStop;
        notifyTx(bleDev, &response, sizeof(response));

        break;

    default:
        UWBHAL.Log_W("Unknown command, skipping");
        break;
    }


}
void NearbySessionManager::begin(const char* deviceName)
{
    // Created here, where the scheduler is running, not in the constructor,
    // which runs during static initialisation. A binary semaphore, given once,
    // serves as the lock: the core's FreeRTOS is built with configUSE_MUTEXES 0,
    // so xSemaphoreCreateMutex() is not available.
    if (sessionMutex == NULL)
    {
        sessionMutex = xSemaphoreCreateBinary();
        if (sessionMutex != NULL)
            xSemaphoreGive(sessionMutex);
    }

    BLEService nearbyServ("48FE3E40-0817-4BB2-8633-3073689C2DBA"); // create service
    BLECharacteristic accessoryConfigData("95E8D9D5-D8EF-4721-9A4E-807375F53328", BLERead, 128);
    BLEService configServ("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    BLECharacteristic rxChar("6E400002-B5A3-F393-E0A9-E50E24DCCA9E", BLEWrite | BLEWriteWithoutResponse, 128);
    BLECharacteristic txChar("6E400003-B5A3-F393-E0A9-E50E24DCCA9E", BLENotify, 128);
    this->nearbyService = nearbyServ;
    this->accessoryConfigDataChar = accessoryConfigData;
    this->configService = configServ;
    this->rxCharacteristic = rxChar;
    this->txCharacteristic = txChar;

    while (!BLE.begin())
        UWBHAL.Log_E("starting Bluetooth® Low Energy module failed!");
    
    // set the UUID for the service this peripheral advertises
    BLE.setAdvertisedService(configService);
    configService.addCharacteristic(rxCharacteristic);
    configService.addCharacteristic(txCharacteristic);
    BLE.addService(configService);
    nearbyService.addCharacteristic(accessoryConfigDataChar);
    BLE.addService(nearbyService);
    BLE.setEventHandler(BLEConnected, blePeripheralConnectHandler);
    BLE.setEventHandler(BLEDisconnected, blePeripheralDisconnectHandler);
    rxCharacteristic.setEventHandler(BLEWritten, rxCharacteristicWritten);
    // set the local name peripheral advertises
    BLE.setLocalName(deviceName);
    BLE.setDeviceName(deviceName);
    txValueHandle = nearbyBleValueHandle(txCharacteristic);
}

void NearbySessionManager::poll(void)
{
    if (!bleInitialized)
    {
        BLE.advertise();
        bleInitialized = true;
    }
    // Turn advertising back on once a teardown's settle window has passed.
    resumeAdvertisingIfReady();
    BLE.poll();

}

NearbySession &NearbySessionManager::find(BLEDevice dev) 
{
    NearbySession *tempSession;
    NearbySession *found = nullptr;
    bool locked = lockSessions();
    for (int i = 0; i < numSessions; i++)
    {

        tempSession = (NearbySession *)sessions[i];

        if (tempSession->bleAddress() == dev.address())
        {
            found = (NearbySession *)sessions[i];
            break;
        }
    }
    if (locked)
        unlockSessions();
    if (found != nullptr)
        return *found;
    return emptySession;
}

bool NearbySessionManager::addSession(NearbySession &sess)
{
    bool locked = lockSessions();
    if (numSessions >= maxSessions)
    {
        if (locked) unlockSessions();
        return false;
    }

    // One session per phone.
    for (int i = 0; i < numSessions; i++)
    {
        if (((NearbySession *)sessions[i])->bleAddress() == sess.bleAddress())
        {
            if (locked) unlockSessions();
            return false;
        }
    }

    NearbySession *newSess = new NearbySession();
    newSess->sessionID(sess.sessionID());
    newSess->sessionType(sess.sessionType());
    newSess->bleDevice(sess.bleDevice());

    String addr = sess.bleAddress();
    strncpy(sessionAddr[numSessions], addr.c_str(), kBleAddressLength - 1);
    sessionAddr[numSessions][kBleAddressLength - 1] = '\0';
    sessions[numSessions++] = newSess; //&sess;
    if (locked) unlockSessions();
    return true;
}

// Remove a phone's session by BLE address. Nearby sessions all have session
// ID 0, so deleteSession(sessionID) would remove the first one in the list.
bool NearbySessionManager::deleteSessionByDevice(BLEDevice dev)
{
    String addr = dev.address();
    bool locked = lockSessions(); // guards the delete and the array shift
    for (int i = 0; i < numSessions; ++i)
    {
        NearbySession *s = (NearbySession *)sessions[i];
        if (s->bleAddress() == addr)
        {
            // Unlink first, then delete, so the ranging task never sees a
            // pointer to a deleted session.
            for (int j = i; j < numSessions - 1; ++j)
            {
                sessions[j] = sessions[j + 1];
                memcpy(sessionAddr[j], sessionAddr[j + 1], kBleAddressLength);
            }
            numSessions--;
            sessions[numSessions] = nullptr;
            sessionAddr[numSessions][0] = '\0';
            delete s;
            if (locked) unlockSessions();
            return true;
        }
    }
    if (locked) unlockSessions();
    return false;
}

bool NearbySessionManager::findBySessionHandle(uint32_t sessionHandle, char *bleAddress, size_t bleAddressSize)
{
    // Called from the ranging callback (UWB stack task). Never blocks: if the
    // list is being changed right now, this one notification is not attributed.
    // The address is copied from sessionAddr[] (no String, no heap) before the
    // lock is released, so no pointer into the list leaves this function.
    if (bleAddress == nullptr || bleAddressSize == 0)
        return false;
    bleAddress[0] = '\0';

    bool found = false;
    bool locked = tryLockSessions();
    if (!locked && sessionMutex != NULL)
        return false;
    for (int i = 0; i < numSessions; i++)
    {
        if (sessions[i]->sessionHandle() == sessionHandle)
        {
            strncpy(bleAddress, sessionAddr[i], bleAddressSize - 1);
            bleAddress[bleAddressSize - 1] = '\0';
            found = true;
            break;
        }
    }
    if (locked)
        unlockSessions();
    return found;
}

NearbySessionManager &NearbySessionManager::instance()
{
    static NearbySessionManager instance;

    return instance;
}

NearbySessionManager &UWBNearbySessionManager = UWBNearbySessionManager.instance();

