/*
 * Pin Monitor - Adafruit Feather nRF52840 Express
 * Tracks pins 14, 15, 16, 17 over time
 * Output format compatible with Arduino Serial Plotter and Excel
 */

#include <bluefruit.h>

// Pins to monitor
const int pinsToMonitor[] = {14, 15, 16, 17};
const int numPins = 4;

void setup() {
  // Initialize Serial
  Serial.begin(115200);
  while (!Serial && millis() < 5000) delay(10);
  
  // Initialize Bluefruit (required for Serial on nRF52840)
  Bluefruit.begin();
  
  delay(1000);
  
  // Print header for Serial Plotter/Excel
  // Tab-separated format works with both Serial Plotter and Excel (copy as CSV)
  Serial.print("Time(ms)");
  for (int i = 0; i < numPins; i++) {
    Serial.print("\tPin");
    Serial.print(pinsToMonitor[i]);
    Serial.print("_Raw");
    Serial.print("\tPin");
    Serial.print(pinsToMonitor[i]);
    Serial.print("_Voltage");
  }
  Serial.println();
  
  // Initialize pins
  for (int i = 0; i < numPins; i++) {
    pinMode(pinsToMonitor[i], INPUT);
  }
  
  delay(100);
}

void loop() {
  unsigned long currentTime = millis();
  
  // Print timestamp
  Serial.print(currentTime);
  
  // Read and print each pin
  for (int i = 0; i < numPins; i++) {
    int pin = pinsToMonitor[i];
    
    // Read analog value
    // nRF52840 ADC is 10-bit (0-1023) with 3.6V reference
    int rawValue = analogRead(pin);
    
    // Convert to voltage
    // nRF52840: 10-bit ADC, 3.6V reference
    // Voltage = (rawValue / 1023.0) * 3.6
    float voltage = (rawValue / 1023.0) * 3.6;
    
    // Print tab-separated values (works with Serial Plotter and Excel)
    Serial.print("\t");
    Serial.print(rawValue);
    Serial.print("\t");
    Serial.print(voltage, 3);
  }
  
  Serial.println();  // New line for next reading
  
  delay(100);  // Sample every 100ms (10 samples per second)
}
