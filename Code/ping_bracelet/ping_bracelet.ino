/*
 * Ping Bracelet - BLE Buzzer Control
 * Pin 23: Buzzer
 * 
 * Commands via BLE UART:
 *   buzz <ms> <power>  - Buzz for ms milliseconds at power (0.0-1.0)
 */

 #include <bluefruit.h>

 BLEUart bleuart;  // UART service for commands
 BLEService batteryService = BLEService(0x180F);  // Battery Service UUID
 BLECharacteristic batteryLevelChar = BLECharacteristic(0x2A19);  // Battery Level Characteristic UUID
 
 #define BUZZER_PIN 23
 #define TOUCH_PIN 18  // Touch sensor pin (can be any digital pin)
 #define BATTERY_PIN 14  // Battery voltage monitoring pin
 #define PWM_PERIOD 10  // PWM period in 60milliseconds (10ms = 100Hz)
 #define TOUCH_THRESHOLD_PERCENT 999 // Touch threshold as percentage of baseline (10% increase = touch)
 
 // Buzzer state
 bool buzzerActive = false;
 unsigned long buzzerStartTime = 0;
 unsigned long buzzerDuration = 0;
 float buzzerPower = 1.0;  // Power level 0.0-1.0
 unsigned long lastPWMUpdate = 0;
 bool pwmState = false;
 
 // Ramp state
 bool rampActive = false;
 unsigned long rampStartTime = 0;
 unsigned long rampDuration = 0;
 float rampMaxPower = 0.0;
 
// Touch sensor state
uint32_t touchBaseline = 0;
bool isTouched = false;
unsigned long lastTouchRead = 0;
const unsigned long TOUCH_READ_INTERVAL = 200;  // Read every 200ms

// Noise filtering - average last few readings
uint32_t touchValueHistory[5] = {0};
int touchHistoryIndex = 0;
bool touchHistoryFilled = false;
 
 // Ping feature state (touch-triggered ramp and buzz)
 enum PingState {
   PING_IDLE,
   PING_TOUCH_HOLDING,      // Touch held, waiting for 200ms
   PING_RAMPING,            // Ramp in progress
   PING_WAITING_AFTER_RAMP, // Waiting 200ms after ramp completes
   PING_BUZZING             // Final buzz in progress
 };
 
 PingState pingState = PING_IDLE;
 unsigned long touchStartTime = 0;
 unsigned long pingWaitStartTime = 0;
 unsigned long touchReleaseStartTime = 0;  // Track when touch was last released
 const unsigned long TOUCH_HOLD_TIME = 300;      // Touch must be held for 200ms
 const unsigned long PING_RAMP_TIME = 800;      // Ramp duration: 1200ms
 const float PING_RAMP_POWER = 0.6;              // Ramp to 60% power
 const unsigned long PING_WAIT_AFTER_RAMP = 400; // Wait 200ms after ramp
 const unsigned long PING_BUZZ_TIME = 50;       // Final buzz: 100ms
 const float PING_BUZZ_POWER = 1;              // Final buzz at 60% power
 const unsigned long TOUCH_RELEASE_DEBOUNCE = 100;  // Require 100ms of no touch before cancelling ramp
 
 // Asynchronous touch reading state machine
 enum TouchState {
   TOUCH_IDLE,
   TOUCH_DISCHARGING,
   TOUCH_CHARGING,
   TOUCH_MEASURING
 };
 
 TouchState touchState = TOUCH_IDLE;
 unsigned long touchStateStartTime = 0;
 unsigned long touchMeasuringStartTime = 0;  // Track when measuring started for stabilization delay
 uint32_t touchCurrentCount = 0;
 
 void setup() {
   // Initialize Serial
   Serial.begin(115200);
   while (!Serial && millis() < 5000) delay(10);
   
   // Initialize Bluefruit (required for Serial on this board)
   Bluefruit.begin();
   Bluefruit.setTxPower(4);
   Bluefruit.setName("Ping Bracelet");
   
   delay(2000);
   
   Serial.println("Ping Bracelet Starting");
   Serial.print("Buzzer Pin: ");
   Serial.println(BUZZER_PIN);
   Serial.print("Touch Pin: ");
   Serial.println(TOUCH_PIN);
   
   // Set up buzzer pin
   pinMode(BUZZER_PIN, OUTPUT);
   digitalWrite(BUZZER_PIN, LOW);
   
  // Set up touch sensor pin (will be configured dynamically during measurement)
  pinMode(TOUCH_PIN, INPUT);
   
   // Calibrate touch sensor
   Serial.println("Calibrating touch sensor...");
   Serial.println("Please do NOT touch the sensor during calibration...");
   delay(1000);
   calibrateTouchSensor();
   
   // Set connection callbacks
   Bluefruit.Periph.setConnectCallback(connect_callback);
   Bluefruit.Periph.setDisconnectCallback(disconnect_callback);
   
   // Configure and Start BLE UART Service
   bleuart.begin();
   
   // Configure and Start BLE Battery Service
   batteryService.begin();
   
   // Configure Battery Level Characteristic
   // Properties: Read, Notify
   batteryLevelChar.setProperties(CHR_PROPS_READ | CHR_PROPS_NOTIFY);
   batteryLevelChar.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
   batteryLevelChar.setFixedLen(1);  // Battery level is 1 byte (0-100)
   batteryLevelChar.begin();
   
   // Set initial battery level
   updateBatteryLevel();
   
   // Set up and start advertising
   startAdv();
   
   Serial.println("Bracelet ready!");
   Serial.println("Send commands via nRF Connect UART:");
   Serial.println("  buzz <ms> <power>  - Buzz for ms at power (0.0-1.0)");
   Serial.println("  ramp <ms> <maxpower>  - Ramp up to maxpower over ms");
 }
 
 void startAdv(void) {
   Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
   Bluefruit.Advertising.addTxPower();
   
   // Include UART service
   Bluefruit.Advertising.addService(bleuart);
   
   // Include Battery service
   Bluefruit.Advertising.addService(batteryService);
   
   Bluefruit.Advertising.addName();
   
   Bluefruit.Advertising.restartOnDisconnect(true);
   Bluefruit.Advertising.setInterval(32, 244);
   Bluefruit.Advertising.setFastTimeout(30);
   Bluefruit.Advertising.start(0);
   
   Serial.println("Advertising with UART service");
 }
 
 void connect_callback(uint16_t conn_handle) {
   BLEConnection* connection = Bluefruit.Connection(conn_handle);
   
   char central_name[32] = { 0 };
   connection->getPeerName(central_name, sizeof(central_name));
   
   Serial.print("Connected to: ");
   Serial.println(central_name);
   
   // Send welcome message via BLE
   bleuart.println("Ping Bracelet connected!");
   bleuart.println("Commands: buzz <ms> <power>, ramp <ms> <maxpower>, battery");
 }
 
 void disconnect_callback(uint16_t conn_handle, uint8_t reason) {
   Serial.print("Disconnected, reason = 0x");
   Serial.println(reason, HEX);
 }
 
 void processCommand(String command) {
   command.trim();
   command.toLowerCase();
   
   Serial.print("Command received: ");
   Serial.println(command);
   
   // Parse "buzz <ms> <power>"
   if (command.startsWith("buzz ")) {
     int firstSpace = command.indexOf(' ', 5);
     if (firstSpace > 0) {
       // Get power value (may be at end of string or have trailing space)
       String powerStr = command.substring(firstSpace + 1);
       powerStr.trim();  // Remove any trailing whitespace
       
       unsigned long buzzTime = command.substring(5, firstSpace).toInt();
       float power = powerStr.toFloat();
       
       Serial.print("Parsed: time=");
       Serial.print(buzzTime);
       Serial.print(", power=");
       Serial.println(power);
       
       // Validate power range (0.0-1.0)
       if (power < 0.0) power = 0.0;
       if (power > 1.0) power = 1.0;
       
       if (buzzTime > 0 && buzzTime <= 10000) {
         Serial.print("Buzzing for ");
         Serial.print(buzzTime);
         Serial.print("ms at power ");
         Serial.println(power);
         
         bleuart.print("Buzzing for ");
         bleuart.print(buzzTime);
         bleuart.print("ms at power ");
         bleuart.println(power);
         
         // Start buzzer
         buzzerActive = true;
         buzzerStartTime = millis();
         buzzerDuration = buzzTime;
         buzzerPower = power;
         
         // Set initial state based on power
         Serial.print("Setting buzzer pin ");
         Serial.print(BUZZER_PIN);
         if (power >= 1.0) {
           Serial.println(" HIGH");
           digitalWrite(BUZZER_PIN, HIGH);
           pwmState = true;
         } else if (power > 0.0) {
           // For PWM mode, always start LOW and let PWM logic handle the first cycle
           // This prevents any initial spike
           Serial.println(" LOW (PWM mode start)");
           digitalWrite(BUZZER_PIN, LOW);
           pwmState = false;
         } else {
           Serial.println(" LOW (off)");
           digitalWrite(BUZZER_PIN, LOW);
           pwmState = false;
         }
       } else {
         bleuart.println("Error: Time must be 1-10000ms");
       }
     } else {
       bleuart.println("Error: Invalid format. Use: buzz <ms> <power>");
     }
   }
   // Parse "ramp <ms> <maxpower>"
   else if (command.startsWith("ramp ")) {
     int firstSpace = command.indexOf(' ', 5);
     if (firstSpace > 0) {
       // Get power value (may be at end of string or have trailing space)
       String powerStr = command.substring(firstSpace + 1);
       powerStr.trim();  // Remove any trailing whitespace
       
       unsigned long rampTime = command.substring(5, firstSpace).toInt();
       float maxPower = powerStr.toFloat();
       
       Serial.print("Parsed: time=");
       Serial.print(rampTime);
       Serial.print(", maxpower=");
       Serial.println(maxPower);
       
       // Validate power range (0.0-1.0)
       if (maxPower < 0.0) maxPower = 0.0;
       if (maxPower > 1.0) maxPower = 1.0;
       
       if (rampTime > 0 && rampTime <= 10000) {
         Serial.print("Ramping to power ");
         Serial.print(maxPower);
         Serial.print(" over ");
         Serial.print(rampTime);
         Serial.println("ms");
         
         bleuart.print("Ramping to power ");
         bleuart.print(maxPower);
         bleuart.print(" over ");
         bleuart.print(rampTime);
         bleuart.println("ms");
         
         // Start ramp
         rampActive = true;
         rampStartTime = millis();
         rampDuration = rampTime;
         rampMaxPower = maxPower;
       } else {
         bleuart.println("Error: Time must be 1-10000ms");
       }
     } else {
       bleuart.println("Error: Invalid format. Use: ramp <ms> <maxpower>");
     }
   }
   // Parse "battery" or "bat" command
   else if (command == "battery" || command == "bat") {
     float batteryVoltage = readBatteryVoltage();
     bleuart.print("Battery: ");
     bleuart.print(batteryVoltage, 3);
     bleuart.println(" V");
     Serial.print("Battery voltage: ");
     Serial.print(batteryVoltage, 3);
     Serial.println(" V");
   }
   // Parse "recalibrate" or "calibrate" command
   else if (command == "recalibrate" || command == "calibrate") {
     bleuart.println("Recalibrating touch sensor...");
     Serial.println("Recalibrating touch sensor...");
     calibrateTouchSensor();
     bleuart.println("Calibration complete!");
   }
   else {
     Serial.println("Unknown command");
     bleuart.println("Unknown command!");
     bleuart.println("Available: buzz <ms> <power>, ramp <ms> <maxpower>, battery, recalibrate");
   }
 }
 
 // Read battery voltage from pin 14
 float readBatteryVoltage() {
   // Read analog value
   // nRF52840 ADC is 10-bit (0-1023) with 3.6V reference
   int rawValue = analogRead(BATTERY_PIN);
   
   // Convert to voltage at the pin (after voltage divider)
   // nRF52840: 10-bit ADC, 3.6V reference
   // Voltage = (rawValue / 1023.0) * 3.6
   float pinVoltage = (rawValue / 1023.0) * 3.6;
   
   // Pin 14 is connected through a voltage divider
   // Calibration: 0.222V reading = 4.23V actual battery
   // Divider ratio = 4.23 / 0.222 ≈ 19.05
   // Using approximately 19:1 divider ratio
   const float DIVIDER_RATIO = 19.05;
   float batteryVoltage = pinVoltage * DIVIDER_RATIO;
   
   return batteryVoltage;
 }
 
 // Convert battery voltage to percentage (0-100)
 // LiPo battery: 4.2V = 100%, 3.0V = 0% (adjust as needed)
 // Uses resting voltage (no load) for more accurate percentage
 uint8_t voltageToPercentage(float voltage) {
   // LiPo typical range: 4.2V (full) to 3.0V (empty)
   // These values are for RESTING voltage (no load)
   // Under load, voltage will be lower due to voltage sag
   const float minVoltage = 3.0;  // Empty battery (resting)
   const float maxVoltage = 4.2;  // Full battery (resting)
   
   if (voltage >= maxVoltage) return 100;
   if (voltage <= minVoltage) return 0;
   
   // Linear interpolation for resting voltage
   uint8_t percentage = (uint8_t)(((voltage - minVoltage) / (maxVoltage - minVoltage)) * 100.0);
   return percentage;
 }
 
 // Track battery voltage over time to get resting voltage
 float getRestingBatteryVoltage() {
   static float voltageHistory[10] = {0};
   static int historyIndex = 0;
   static unsigned long lastUpdate = 0;
   static bool historyFilled = false;
   
   float currentVoltage = readBatteryVoltage();
   unsigned long now = millis();
   
   // Only update history when not buzzing (to get resting voltage)
   if (!buzzerActive && (now - lastUpdate > 1000)) {  // Update every 1 second when idle
     voltageHistory[historyIndex] = currentVoltage;
     historyIndex = (historyIndex + 1) % 10;
     if (historyIndex == 0) historyFilled = true;
     lastUpdate = now;
   }
   
   // Calculate average of recent readings (resting voltage)
   float sum = 0;
   int count = historyFilled ? 10 : historyIndex;
   if (count == 0) return currentVoltage;  // No history yet, return current
   
   for (int i = 0; i < count; i++) {
     sum += voltageHistory[i];
   }
   
   return sum / count;  // Return average (resting voltage)
 }
 
 // Update BLE Battery Level characteristic
 void updateBatteryLevel() {
   // Use resting voltage (average of recent idle readings) for more accurate percentage
   float restingVoltage = getRestingBatteryVoltage();
   uint8_t percentage = voltageToPercentage(restingVoltage);
   
   // Always output to Serial
   static unsigned long lastDebug = 0;
   if (millis() - lastDebug > 10000) {  // Every 10 seconds
     lastDebug = millis();
     Serial.print("Battery: ");
     Serial.print(restingVoltage, 3);
     Serial.print("V (");
     Serial.print(percentage);
     Serial.println("%)");
   }
   
   // Update BLE if connected
   if (Bluefruit.connected()) {
     // Write battery level (0-100) to characteristic
     batteryLevelChar.write8(percentage);
     
     // Notify subscribers of battery level change
     batteryLevelChar.notify8(percentage);
   }
 }
 
 void updateBuzzer() {
   if (buzzerActive) {
     unsigned long elapsed = millis() - buzzerStartTime;
     
     if (elapsed >= buzzerDuration) {
       // Stop buzzer
       buzzerActive = false;
       digitalWrite(BUZZER_PIN, LOW);
       pwmState = false;
       Serial.println("Buzzer stopped");
       bleuart.println("Buzzer done!");
     } else {
       // Software PWM: toggle pin based on power level
       unsigned long currentTime = millis();
       
       if (buzzerPower <= 0.0) {
         digitalWrite(BUZZER_PIN, LOW);
       } else if (buzzerPower >= 1.0) {
         digitalWrite(BUZZER_PIN, HIGH);
       } else {
         // PWM mode: calculate duty cycle
         // Use continuous timer (not relative to buzzerStartTime) for smooth transitions
         // This ensures PWM cycles continuously even when power changes during ramp
         unsigned long periodTime = currentTime % PWM_PERIOD;
         unsigned long highTime = (unsigned long)(buzzerPower * PWM_PERIOD);
         
         if (periodTime < highTime) {
           if (!pwmState) {
             digitalWrite(BUZZER_PIN, HIGH);
             pwmState = true;
           }
         } else {
           if (pwmState) {
             digitalWrite(BUZZER_PIN, LOW);
             pwmState = false;
           }
         }
       }
     }
   }
 }
 
 // Helper function to trigger buzz internally (used by ramp)
 void triggerBuzz(unsigned long duration, float power) {
   // Start buzzer
   buzzerActive = true;
   buzzerStartTime = millis();
   buzzerDuration = duration;
   buzzerPower = power;
   pwmState = false;  // Initialize PWM state
   
   // Set initial state based on power
   if (power >= 1.0) {
     digitalWrite(BUZZER_PIN, HIGH);
     pwmState = true;
   } else if (power > 0.0) {
     digitalWrite(BUZZER_PIN, LOW);
     pwmState = false;
   } else {
     digitalWrite(BUZZER_PIN, LOW);
     pwmState = false;
   }
 }
 
// Update ramp state and continuously update power
// Note: For ping feature ramps, updatePingFeature() controls completion timing
void updateRamp() {
  if (rampActive) {
    unsigned long elapsed = millis() - rampStartTime;
    
    // Only auto-complete if this is NOT a ping feature ramp
    // Ping feature ramps are controlled by updatePingFeature()
    // We can detect ping ramps by checking if we're in PING_RAMPING state
    bool isPingRamp = (pingState == PING_RAMPING);
    
    if (elapsed >= rampDuration && !isPingRamp) {
      // Ramp complete - stop the buzzer (only for non-ping ramps)
      rampActive = false;
      buzzerActive = false;
      digitalWrite(BUZZER_PIN, LOW);
      pwmState = false;
      Serial.println("Ramp complete");
      bleuart.println("Ramp complete!");
    } else {
      // Calculate current power (linear ramp from 0 to maxPower)
      float progress = (float)elapsed / (float)rampDuration;
      // Clamp progress to 1.0 to prevent overshooting
      if (progress > 1.0) progress = 1.0;
      float currentPower = progress * rampMaxPower;
      
      // Continuously update buzzer power without restarting
      // This prevents PWM cycle resets that cause pauses
      if (!buzzerActive) {
        // Start buzzer if not already active
        // Set duration longer than ramp to ensure ramp controls timing
        buzzerActive = true;
        buzzerStartTime = rampStartTime;  // Use ramp start time for PWM calculation
        buzzerDuration = rampDuration + 1000;  // Slightly longer than ramp to ensure ramp completes first
      }
      buzzerPower = currentPower;
    }
  }
}
 
 void loop() {
   // Check for incoming UART data from nRF Connect
   if (bleuart.available()) {
     String command = bleuart.readStringUntil('\n');
     processCommand(command);
   }
   
   // Update buzzer state (call frequently for PWM) - do this FIRST for smooth PWM
   updateBuzzer();
   
   // Update ramp state
   updateRamp();
   
   // Update ping feature (touch-triggered ramp and buzz) - check before touch sensor
   updatePingFeature();
   
   // Update touch sensor (may take longer, so do after PWM-critical updates)
   updateTouchSensor();
   
   // Update battery level periodically (every 10 seconds)
   static unsigned long lastBatteryUpdate = 0;
   if (millis() - lastBatteryUpdate > 10000) {
     lastBatteryUpdate = millis();
     updateBatteryLevel();
   }
   
   // No delay - loop runs as fast as possible for smooth PWM
   // All timing is handled asynchronously using millis()/micros() comparisons
 }
 
 // Calibrate capacitive touch sensor baseline using discharge time counting
 // Uses blocking method during setup (before main loop starts)
 // This method counts how long the pin takes to discharge - higher capacitance = longer discharge = larger count
 uint32_t readCapacitiveTouch() {
   // Discharge the pin completely
   pinMode(TOUCH_PIN, OUTPUT);
   digitalWrite(TOUCH_PIN, LOW);
   delayMicroseconds(500);  // Longer discharge for better reset
   
   // Charge the pin by setting it HIGH - longer charge = more sensitivity
   digitalWrite(TOUCH_PIN, HIGH);
   delayMicroseconds(5000);  // Increased charge time (5ms) for better sensitivity through plastic
   
   // Switch to floating input - pin will discharge through its capacitance
   // On battery, we need to ensure the pin actually charges before measuring
   pinMode(TOUCH_PIN, INPUT);
   
   // Small delay to let pin stabilize after mode change
   delayMicroseconds(10);
   
   uint32_t count = 0;
   uint32_t timeout = micros() + 100000;  // 100ms timeout max - longer for better measurement
   
   // Count how long pin stays HIGH - when touched, capacitance increases, discharge is slower
   // With pull-up, the pin will discharge through the pull-up resistor and capacitance
   // Use digitalRead - nRF52840 uses 3.3V logic on both USB and battery
   while (digitalRead(TOUCH_PIN) == HIGH && micros() < timeout) {
     count++;
     // No delay - tight loop for maximum sensitivity
   }
   
   return count;
 }
 
 void calibrateTouchSensor() {
   uint32_t sum = 0;
   const int numReadings = 10;  // More readings for better baseline
   Serial.print("Calibrating (");
   Serial.print(numReadings);
   Serial.print(" readings)");
   
   // Use discharge time counting for calibration
   for (int i = 0; i < numReadings; i++) {
     uint32_t reading = readCapacitiveTouch();
     sum += reading;
     
     Serial.print(".");
     if (i < numReadings - 1) {
       delay(200);  // 200ms between readings
     }
   }
   Serial.println();
   
   touchBaseline = sum / numReadings;
   
   Serial.print("Touch baseline: ");
   Serial.println(touchBaseline);
   Serial.print("Touch threshold: ");
   Serial.print(touchBaseline);
   Serial.print(" * ");
   Serial.print(TOUCH_THRESHOLD_PERCENT);
   Serial.print(" = ");
   Serial.println(calculateTouchThreshold());
   Serial.println("Calibration complete!");
 }
 
 // Calculate touch threshold based on baseline
 uint32_t calculateTouchThreshold() {
   return touchBaseline * TOUCH_THRESHOLD_PERCENT;
 }
 
 // Fully asynchronous touch sensor reading using discharge time counting
 // Processes one step per loop iteration - never blocks, works independently of PWM
 void updateTouchSensor() {
   unsigned long currentMicros = micros();
   unsigned long currentMillis = millis();
   
  switch (touchState) {
    case TOUCH_IDLE:
      // Start a new reading cycle if enough time has passed
      if (currentMillis - lastTouchRead >= TOUCH_READ_INTERVAL) {
        touchState = TOUCH_DISCHARGING;
        touchStateStartTime = currentMicros;
        touchCurrentCount = 0;  // Reset count at start of new cycle
        
        // Start discharging
        pinMode(TOUCH_PIN, OUTPUT);
        digitalWrite(TOUCH_PIN, LOW);
      }
      break;
       
     case TOUCH_DISCHARGING:
       // Discharge for longer to ensure complete discharge (especially on battery)
       // Increased to 2000 microseconds (2ms) for better reset on battery
       if (currentMicros - touchStateStartTime >= 2000) {
         // Start charging
         digitalWrite(TOUCH_PIN, HIGH);
         touchState = TOUCH_CHARGING;
         touchStateStartTime = currentMicros;
       }
       break;
       
    case TOUCH_CHARGING:
      // Charge for longer on battery - need more time to ensure pin is fully charged
      // Increased to 100000 microseconds (100ms) for maximum sensitivity
      // Longer charge = more charge stored = more sensitive to capacitance changes
      if (currentMicros - touchStateStartTime >= 100000) {
         // Verify pin is actually HIGH before switching to INPUT
         // If it's not HIGH, the charge didn't work (battery voltage issue)
         if (digitalRead(TOUCH_PIN) == HIGH) {
          // Pin is HIGH, safe to switch to INPUT (floating) for measurement
          pinMode(TOUCH_PIN, INPUT);
          touchState = TOUCH_MEASURING;
          touchStateStartTime = currentMicros;
          touchCurrentCount = 0;
          touchMeasuringStartTime = currentMicros;
         } else {
           // Charge failed - pin is not HIGH, skip this reading
           // Reset to IDLE and try again next cycle
           // IMPORTANT: Do NOT modify isTouched - keep last known state
           touchState = TOUCH_IDLE;
           lastTouchRead = currentMillis;  // Don't wait full interval, try again soon
         }
       }
       break;
       
     case TOUCH_MEASURING:
       // Update currentMicros inside this state to ensure fresh timing
       currentMicros = micros();
       
       // Allow 10 microseconds for pin to stabilize after mode change
       if (currentMicros - touchMeasuringStartTime < 10) {
         // Still stabilizing, don't measure yet
         break;
       }
       
       // Pin should be HIGH at this point (we verified it before switching to INPUT)
       // If it's not HIGH, something went wrong - skip this reading
       int pinState = digitalRead(TOUCH_PIN);
       if (pinState != HIGH && touchCurrentCount == 0) {
         // Pin is LOW when it should be HIGH - measurement failed
         // Reset to IDLE and try again next cycle (don't output error, just skip)
         // IMPORTANT: Do NOT modify isTouched - keep last known state
         touchState = TOUCH_IDLE;
         lastTouchRead = currentMillis;
         break;
       }
       
      // Measure discharge time - do multiple checks per loop iteration for accuracy
      // This is fast enough not to block PWM but accurate enough to match calibration
      if (pinState == HIGH) {
        // Count multiple times per loop iteration (fast but non-blocking)
        // Increased to 1000 increments per call for better sensitivity
        // The loop will be called many times per second, so we'll still get accurate counts
        for (int i = 0; i < 1000; i++) {
          if (digitalRead(TOUCH_PIN) == HIGH) {
            touchCurrentCount++;
          } else {
            break;  // Pin discharged, exit loop
          }
        }
         
        // Check for timeout (200ms max) - use fresh currentMicros (increased for better measurement)
        if (currentMicros - touchStateStartTime > 200000) {
         // Timeout - record reading and complete
         // Add to history for filtering
         touchValueHistory[touchHistoryIndex] = touchCurrentCount;
         touchHistoryIndex = (touchHistoryIndex + 1) % 5;
         if (touchHistoryIndex == 0) touchHistoryFilled = true;
         
         // Calculate average of recent readings to reduce noise
         uint32_t sum = 0;
         int count = touchHistoryFilled ? 5 : touchHistoryIndex;
         for (int i = 0; i < count; i++) {
           sum += touchValueHistory[i];
         }
         uint32_t averagedValue = count > 0 ? sum / count : touchCurrentCount;
         
         int32_t diff = (int32_t)averagedValue - (int32_t)touchBaseline;
         // Touch INCREASES capacitance = POSITIVE diff
         // Threshold is percentage of baseline (e.g., 10% = 0.1)
         uint32_t threshold = (uint32_t)(touchBaseline * TOUCH_THRESHOLD_PERCENT);
         isTouched = (diff > 0 && (uint32_t)diff > threshold);
           
          // Debug output
          static unsigned long lastDebugOutput = 0;
          if (currentMillis - lastDebugOutput >= 200) {
            lastDebugOutput = currentMillis;
            String touchMsg = "Touch: state=" + String(touchState) + 
                             " | raw=" + String(touchCurrentCount) + 
                             " | avg=" + String(averagedValue) + 
                             " | baseline=" + String(touchBaseline) + 
                             " | diff=" + String(diff) + 
                             " | threshold=" + String(threshold) +
                             " | isTouched=" + String(isTouched ? "TRUE" : "FALSE");
            Serial.println(touchMsg);
            // Also send over BLE if connected
            if (Bluefruit.connected()) {
              bleuart.println(touchMsg);
            }
          }
          
          // Reset for next cycle
          touchState = TOUCH_IDLE;
          lastTouchRead = currentMillis;
        }
      } else {
        // Pin discharged - record reading and complete
        // Update currentMicros for fresh timing
        currentMicros = micros();
        currentMillis = millis();
        
        // Add to history for filtering
        touchValueHistory[touchHistoryIndex] = touchCurrentCount;
        touchHistoryIndex = (touchHistoryIndex + 1) % 5;
        if (touchHistoryIndex == 0) touchHistoryFilled = true;
        
        // Calculate average of recent readings to reduce noise
        uint32_t sum = 0;
        int count = touchHistoryFilled ? 5 : touchHistoryIndex;
        for (int i = 0; i < count; i++) {
          sum += touchValueHistory[i];
        }
        uint32_t averagedValue = count > 0 ? sum / count : touchCurrentCount;
        
        int32_t diff = (int32_t)averagedValue - (int32_t)touchBaseline;
        // Touch INCREASES capacitance = POSITIVE diff
        // Threshold is percentage of baseline (e.g., 10% = 0.1)
        uint32_t threshold = (uint32_t)(touchBaseline * TOUCH_THRESHOLD_PERCENT);
        isTouched = (diff > 0 && (uint32_t)diff > threshold);
        
        // Debug output
        static unsigned long lastDebugOutput = 0;
        if (currentMillis - lastDebugOutput >= 200) {
          lastDebugOutput = currentMillis;
          String touchMsg = "Touch: state=" + String(touchState) + 
                           " | raw=" + String(touchCurrentCount) + 
                           " | avg=" + String(averagedValue) + 
                           " | baseline=" + String(touchBaseline) + 
                           " | diff=" + String(diff) + 
                           " | threshold=" + String(threshold) +
                           " | isTouched=" + String(isTouched ? "TRUE" : "FALSE");
           Serial.println(touchMsg);
           // Also send over BLE if connected
           if (Bluefruit.connected()) {
             bleuart.println(touchMsg);
           }
         }
         
         // Reset for next cycle
         touchState = TOUCH_IDLE;
         lastTouchRead = currentMillis;
       }
       break;
   }
 }
 
 // Update ping feature: touch-triggered ramp and buzz
 void updatePingFeature() {
   unsigned long currentMillis = millis();
   
   switch (pingState) {
     case PING_IDLE:
       // Wait for touch to start
       if (isTouched) {
         touchStartTime = currentMillis;
         pingState = PING_TOUCH_HOLDING;
       }
       break;
       
     case PING_TOUCH_HOLDING:
       // Check if touch is still active and held for 200ms
       if (!isTouched) {
         // Touch released before 200ms, cancel
         pingState = PING_IDLE;
         touchReleaseStartTime = 0;  // Reset debounce timer
       } else if (currentMillis - touchStartTime >= TOUCH_HOLD_TIME) {
         // Touch held for 200ms, start ramp
         pingState = PING_RAMPING;
         touchReleaseStartTime = 0;  // Reset debounce timer
         
         // Start ramp: 1200ms to 0.6 power
         rampActive = true;
         rampStartTime = currentMillis;
         rampDuration = PING_RAMP_TIME;
         rampMaxPower = PING_RAMP_POWER;
         
         Serial.println("Ping: Starting ramp (touch held 200ms)");
       }
       break;
       
     case PING_RAMPING:
       // Monitor touch during ramp - cancel if touch stops (with debounce)
       if (!isTouched) {
         // Touch not detected - start debounce timer
         if (touchReleaseStartTime == 0) {
           touchReleaseStartTime = currentMillis;
         }
         
         // Only cancel if touch has been released for debounce duration
         if (currentMillis - touchReleaseStartTime >= TOUCH_RELEASE_DEBOUNCE) {
           // Touch released for long enough, cancel everything
           pingState = PING_IDLE;
           rampActive = false;
           buzzerActive = false;
           digitalWrite(BUZZER_PIN, LOW);
           pwmState = false;
           touchReleaseStartTime = 0;  // Reset debounce timer
           Serial.println("Ping: Cancelled (touch released during ramp)");
         }
       } else {
         // Touch is active - reset debounce timer
         touchReleaseStartTime = 0;
         
         // Check if ramp is complete
         unsigned long rampElapsed = currentMillis - rampStartTime;
         if (rampElapsed >= rampDuration) {
           // Ramp complete, wait 200ms
           pingState = PING_WAITING_AFTER_RAMP;
           pingWaitStartTime = currentMillis;
           rampActive = false;
           buzzerActive = false;
           digitalWrite(BUZZER_PIN, LOW);
           pwmState = false;
           touchReleaseStartTime = 0;  // Reset debounce timer
           Serial.println("Ping: Ramp complete, waiting 200ms");
         }
       }
       break;
       
     case PING_WAITING_AFTER_RAMP:
       // Wait 200ms after ramp completes
       if (currentMillis - pingWaitStartTime >= PING_WAIT_AFTER_RAMP) {
         // Start final buzz
         pingState = PING_BUZZING;
         buzzerActive = true;
         buzzerStartTime = currentMillis;
         buzzerDuration = PING_BUZZ_TIME;
         buzzerPower = PING_BUZZ_POWER;
         
         // Set initial state
         if (PING_BUZZ_POWER >= 1.0) {
           digitalWrite(BUZZER_PIN, HIGH);
           pwmState = true;
         } else {
           digitalWrite(BUZZER_PIN, LOW);
           pwmState = false;
         }
         
         Serial.println("Ping: Starting final buzz");
       }
       break;
       
     case PING_BUZZING:
       // Check if buzz is complete
       if (!buzzerActive) {
         // Buzz complete, send notification and reset
         pingState = PING_IDLE;
         
         // Send BLE notification
         if (Bluefruit.connected()) {
           bleuart.println("ping sent!");
         }
         Serial.println("Ping: Complete! Notification sent.");
       }
       break;
   }
 }
 
 