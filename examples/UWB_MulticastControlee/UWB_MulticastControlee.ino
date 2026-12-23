#include <PortentaUWBShield.h>


/**
 * this demo shows how to setup the Portenta UWB Shield as a
 * Two-Way Ranging Responder/Controlee in a multicast (one-to-many) session
 * It expects a counterpart running the UWB_OneToMany example
 * Each controlee needs its own address: UWB_OneToMany ranges with
 * 0x2222, 0x3333, 0x4444 and 0x5555, so change devAddr below on each board
 */


// handler for ranging notifications
void rangingHandler(UWBRangingData &rangingData) {
  Serial.print("GOT RANGING DATA - Type: "  );
  Serial.println(rangingData.measureType());
  if(rangingData.measureType()==(uint8_t)uwb::MeasurementType::TWO_WAY)
  {

    RangingMeasures twr=rangingData.twoWayRangingMeasure();
    for(int j=0;j<rangingData.available();j++)
    {

      if(twr[j].status==0 && twr[j].distance!=0xFFFF)
      {
        Serial.print("Distance: ");
        Serial.println(twr[j].distance);
      }
    }

  }

}

void setup() {

  Serial.begin(115200);

#if defined(ARDUINO_PORTENTA_C33)
  /* Only the Portenta C33 has an RGB LED. */
  pinMode(LEDR, OUTPUT);
  digitalWrite(LEDR, LOW);
#endif

  //define the source (this device) and destination MAC addresses, using 2-bytes MACs
  //use 0x22,0x22 / 0x33,0x33 / 0x44,0x44 / 0x55,0x55 for the four controlees
  uint8_t devAddr[]={0x22,0x22};
  uint8_t destination[]={0x11,0x11};
  UWBMacAddress srcAddr(UWBMacAddress::Size::SHORT,devAddr);
  UWBMacAddress dstAddr(UWBMacAddress::Size::SHORT,destination);

  // register the ranging notification handler before starting
  UWB.registerRangingCallback(rangingHandler);

  UWB.begin(); //start the UWB stack, use Serial for the log output
  Serial.println("Starting UWB ...");

  //wait until the stack is initialised
  while(UWB.state()!=0)
    delay(10);

  Serial.println("Starting multicast controlee session ...");
  //setup a session with ID 0x11223344, the same as UWB_OneToMany
  UWBRangingControlee myControlee(0x11223344, srcAddr, dstAddr);

  //the controller of UWB_OneToMany ranges in multicast mode:
  //the controlee must use the same mode, set it before init()
  myControlee.rangingParams.multiNodeMode(uwb::MultiNodeMode::MULTICAST);

  //add the session to the session manager, in case you want to manage multiple connections
  UWBSessionManager.addSession(myControlee);

  //prepare the session applying the default parameters
  myControlee.init();

  //start the session
  myControlee.start();

}

void loop() {
#if defined(ARDUINO_PORTENTA_C33)
  /* Only the Portenta C33 has an RGB LED. */
  digitalWrite(LEDR, !digitalRead(LEDR));
#endif
  delay(1000);
}
