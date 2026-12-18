#include <ArduinoBLE.h>
#include <PortentaUWBShield.h>
/**
 * Nearby Interaction with 3rd Party Devices from Apple 
 * (see https://developer.apple.com/nearby-interaction/) 
 * 
 * The implementation also works with UWB-enabled Android devices by using different
 * command IDs
 * 
 * The device and the mobile phone will need to setup a BLE connection before the 
 * actual UWB ranging can start.
 * 
 * The BLE session is used to share the configuration parameters necessary to
 * setup the UWB ranging session
 * 
 * Up to 5 phones can be connected at the same time, each with its own UWB
 * session. The UWB stack is started once in setup() and stays up while phones
 * connect and disconnect: do not call UWB.end() when a phone disconnects. The
 * library stops and removes that phone's UWB session by itself.
 * 
 * The Portenta C33 needs its Wi-Fi/Bluetooth antenna connected for Bluetooth
 * to work.
 * 
 * Examples of UWB-enabled apps working with this demo:
 * 
 * NXP Trimensions AR (https://apps.apple.com/us/app/nxp-trimensions-ar/id1606143205) 
 * Qorvo Nearby Interaction (https://apps.apple.com/us/app/qorvo-nearby-interaction/id1615369084)
 * NXP android demo (source code https://github.com/nxp-uwb/UWBJetpackExample)
 * Truesense Android demo (source code https://github.com/Truesense-it/TSUwbDemo-Android)
 * 
 */

// number of connected BLE clients
uint16_t numConnected = 0;

/**
 * @brief notification handler for ranging daata
 * 
 * @param rangingData the received data
 */
void rangingHandler(UWBRangingData &rangingData) {
  Serial.print("GOT RANGING DATA - Type: "  );
  Serial.println(rangingData.measureType());

  //nearby interaction is based on Double-sided Two-way Ranging method
  if(rangingData.measureType()==(uint8_t)uwb::MeasurementType::TWO_WAY)
  {
    
    //get the TWR (Two-Way Ranging) measurements
    RangingMeasures twr=rangingData.twoWayRangingMeasure();
    //loop for the number of available measurements
    for(int j=0;j<rangingData.available();j++)
    {
      //if the measure is valid
      if(twr[j].status==0 && twr[j].distance!=0xFFFF)
      {
        //print the measure
        Serial.print("Distance: ");
        Serial.println(twr[j].distance);  
      }
    }
   
  }
  
}

/**
 * @brief callback invoked when a BLE client connects
 * 
 * @param dev , the client BLE device
 */
void clientConnected(BLEDevice dev) {
  //increase the number of connected clients
  numConnected++;
  Serial.print("Phone connected: ");
  Serial.print(dev.address());
  Serial.print(" (phones: ");
  Serial.print(numConnected);
  Serial.println(")");
}

/**
 * @brief callback for BLE client disconnection
 * 
 * @param dev 
 */
void clientDisconnected(BLEDevice dev) {
  //the library has already stopped and removed this phone's UWB session;
  //the UWB stack stays up for the next phone, so UWB.end() is not called here
  if (numConnected > 0)
    numConnected--;
  Serial.print("Phone disconnected: ");
  Serial.print(dev.address());
  Serial.print(" (phones: ");
  Serial.print(numConnected);
  Serial.println(")");
}

/**
 * @brief callback for when a UWB session with a client is started
 * 
 * @param dev 
 */
void sessionStarted(BLEDevice dev)
{
  Serial.print("Session started: ");
  Serial.println(dev.address());
}

/**
 * @brief callback for when a UWB session with a client is terminated
 * 
 * @param dev 
 */
void sessionStopped(BLEDevice dev)
{
  Serial.print("Session stopped: ");
  Serial.println(dev.address());
}

void setup() {
 
  Serial.begin(115200);

#if defined(ARDUINO_PORTENTA_C33)
  /* Only the Portenta C33 has an RGB LED. */
  pinMode(LEDR, OUTPUT);
  digitalWrite(LEDR, LOW);
#endif

  Serial.println("nearby interaction app start...");

  //register the callback for ranging data
  UWB.registerRangingCallback(rangingHandler);
  
  //register the callback for client connection/disconnection events
  UWBNearbySessionManager.onConnect(clientConnected);
  UWBNearbySessionManager.onDisconnect(clientDisconnected);

  //register the callbacks for client session start and stop events
  UWBNearbySessionManager.onSessionStart(sessionStarted);
  UWBNearbySessionManager.onSessionStop(sessionStopped);

  //start the UWB stack before BLE, so no phone has to wait for it: UWB.begin()
  //downloads the UWB firmware, which takes about one second
  UWB.begin();  //use Serial for logging
  //UWB.state() returns 0 once the UWB stack answers; wait at most 5 s for it
  unsigned long uwbWaitStart = millis();
  while (UWB.state() != 0 && millis() - uwbWaitStart < 5000)
    delay(100);
  if (UWB.state() != 0) {
    //keep going: BLE still starts, so the error stays visible in the log
    Serial.println("ERROR: the UWB stack did not start within 5 s. Phones can connect over BLE but cannot range. Check the UWB shield and reset the board.");
  }

  //init the BLE services and characteristic, advertise with TS_DCU150 as the device name
  UWBNearbySessionManager.begin("TS_DCU150");
  

}

void loop() {

  //call poll() often, for example every few milliseconds
  delay(5);
  
  //poll the BLE stack
  UWBNearbySessionManager.poll();
}
