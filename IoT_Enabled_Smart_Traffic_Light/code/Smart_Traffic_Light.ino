/*

   Virtual pins(for blynk cloud)
   V0 - Ambulance Detected (LED)
   V1 - Emergency Active (LED)
   V2 - Current Phase (label)
   V3 - J1 Status (label)
   V4 - J2 Status (label)
   V5 - Dominant Frequency (gauge)   <-- unused by new detector
   V6 - Magnitude (gauge)            <-- unused by new detector
   V10 - Remote: Force Emergency (1 ON, 0 OFF)
   V11 - Remote: Force Normal (1 -> returns to normal)
*/

#define BLYNK_TEMPLATE_ID "TMPL3yUeCiBIE"
#define BLYNK_TEMPLATE_NAME "Smart City"
#define BLYNK_AUTH_TOKEN "_LE9P4SBHYsgAUFl7l1J-4LdoAQY6gbR"

#include <WiFi.h>
#include <WiFiClient.h>
#include <BlynkSimpleEsp32.h>
#include <math.h>

char ssid[] = "POCO";
char pass[] = "13112005";

#define MIC_PIN 34  
#define ADC_RESOLUTION_BITS 12

// Junction 1 (red and green)
#define J1_L1_RED 13
#define J1_L1_GREEN 12
#define J1_L2_RED 14
#define J1_L2_GREEN 27
#define J1_L3_RED 26
#define J1_L3_GREEN 25
#define J1_L4_RED 33
#define J1_L4_GREEN 32

// Junction 2 (red and green)
#define J2_L1_RED 15
#define J2_L1_GREEN 2
#define J2_L2_RED 4
#define J2_L2_GREEN 5
#define J2_L3_RED 18
#define J2_L3_GREEN 19
#define J2_L4_RED 21
#define J2_L4_GREEN 23

// ADC Thresholds
const int HIGH_THRESHOLD = 2800; 
const int LOW_THRESHOLD  = 50;   

// Detection & Timing Parameters
const int HITS_REQUIRED  = 3;    
const int PATTERN_WINDOW = 5;    
const unsigned long RESET_TIMEOUT_MS = 5000;      // Reset pattern tracking state after inactivity
const unsigned long DETECTION_HOLD_TIME_MS = 3000; // Keep detection TRUE for this hold period
const unsigned long REPORT_INTERVAL_MS = 100; 

// State machine to track the sequence: Normal -> High -> Low
typedef enum {
  STATE_NORMAL,       
  STATE_HIGH_HIT,     
  STATE_CYCLE_COMPLETE
} DetectionState;

DetectionState current_state = STATE_NORMAL;
int detected_hits = 0; 
int window_counter = 0;       
unsigned long last_hit_time = 0; 

unsigned long last_report_time = 0;
bool is_detected = false; 
unsigned long detection_time = 0; // Timestamp when is_detected was set to TRUE

void triggerEmergencyMode();
int identifyLane();
void reset_pattern_tracking();

void reset_pattern_tracking() {
  current_state = STATE_NORMAL;
  detected_hits = 0;
  window_counter = 0;
}

void check_pattern(int raw_value) {
  unsigned long current_time = millis();
  
  if (current_time - last_hit_time > RESET_TIMEOUT_MS) {
    if (current_state != STATE_NORMAL || detected_hits > 0) {
      reset_pattern_tracking();
    }
  }

  if (is_detected && (current_time - detection_time > DETECTION_HOLD_TIME_MS)) {
      is_detected = false;

      Blynk.virtualWrite(V0, 0);
      Serial.println(">>> DETECTION RESET: Hold time elapsed. Status: FALSE");
      extern unsigned long lastStrongFrame; 
  }

  if (!is_detected) {
      if (current_state != STATE_NORMAL) {
          window_counter++;
          if (window_counter > PATTERN_WINDOW) {
              reset_pattern_tracking();
          }
      }

      switch (current_state) {
        
        case STATE_NORMAL:
          window_counter = 0; 
          if (raw_value >= HIGH_THRESHOLD) {
            current_state = STATE_HIGH_HIT;
            last_hit_time = current_time;
            window_counter = 1; 
          }
          break;
          
        case STATE_HIGH_HIT:
          if (raw_value <= LOW_THRESHOLD) {
            detected_hits++;
            last_hit_time = current_time;
            
            if (detected_hits >= HITS_REQUIRED) {
              is_detected = true;
              detection_time = current_time; // Record the time of detection
              Serial.println(">>> AMBULANCE DETECTED! FINAL STATUS: TRUE");
              extern bool sirenActive;
              extern unsigned long lastStrongFrame;
              extern int detectedLane;
              sirenActive = true;
              lastStrongFrame = millis();
              detectedLane = identifyLane();
              Blynk.virtualWrite(V0, 1);
              Blynk.virtualWrite(V1, 1);
              triggerEmergencyMode();
              reset_pattern_tracking(); 
            } else {
              current_state = STATE_NORMAL;
            }
          }
          break;
          
        case STATE_CYCLE_COMPLETE:
          break;
      }
  }
}

void processAudioFrame() {
  int raw_value = analogRead(MIC_PIN);
  check_pattern(raw_value);
}
#define AMPLITUDE_THRESHOLD 3600.0 
#define DETECTION_CONSECUTIVE 3     
#define AVG_ALPHA 0.3               
#define SIREN_FREQ_MIN 800.0
#define SIREN_FREQ_MAX 1800.0

#define MID_BAND_RATIO_THRESHOLD 0.28  
#define MODULATION_THRESHOLD_HZ 10.0   
#define WEE_MIN_MS 150
#define WEE_MAX_MS 850
#define WEE_REQUIRED_CYCLES 2
#define YELP_MIN_MS  40
#define YELP_MAX_MS 200
#define YELP_REQUIRED_CYCLES 0 

// To confirm if its the siren
#define SUSTAIN_CONFIRM_MS 1050 
#define SIREN_STOP_MS 2000       

#define NORMAL_GREEN_TIME 5000    // 5 s before starting red sequence
#define TRANSITION_TIME 1000       // 1 s all-red transition
#define ALL_RED_TIME 2000
#define EMERGENCY_GREEN_TIME 15000
#define TRAVEL_TIME_J1_TO_J2 5000   // 5 seconds to travel
#define J2_DELAY 5000              // J2 turns green after J1 ka 5s
#define CLEAR_BUFFER 5000          // 5 s delay before next phase

enum SystemMode { NORMAL, EMERGENCY };
SystemMode currentMode = NORMAL;

enum Phase { PHASE_NS, PHASE_EW };
Phase currentPhase = PHASE_NS;

unsigned long phaseStartTime = 0;
unsigned long emergencyStartTime = 0;

int consecutiveDetections = 0;
double lastDominantFreq = 0.0;
unsigned long lastStrongFrame = 0;
double avgMag = 0.0;

int sweepState = 0; 
unsigned long sweepStart = 0;
int weeCycles = 0;
int yelpCycles = 0;


unsigned long combined_match_start = 0;
bool combined_matching = false;
bool sirenActive = false;

bool j2Activated = false, j1TurnedRed = false, j2TurnedRed = false, bufferWaitDone = false;

int detectedLane = 1;

volatile bool remoteOverrideEmergency = false; // if true emergency
volatile bool remoteOverrideNormal = false;    // if true normal

void detectSweep(double domFreq) { }
void resetSweeps(){ }
void resetAllDetectionStates(){  }
double computeMidBandRatio(){ return 0.0; }

void runNormalCycle();
void triggerEmergencyMode();
void runEmergencyCycle();
void returnToNormalMode();
int identifyLane();
int mapLaneJ1ToJ2(int j1Lane);
void initializeTrafficLights();
void setPhase(Phase phase);
void setLane(int junction, int lane, int red, int green);
void setLaneGreen(int junction, int lane);
void allJunctionsRed();

void setup(){
  Serial.begin(115200);
  analogReadResolution(ADC_RESOLUTION_BITS);
  analogSetAttenuation(ADC_11db);

  Blynk.begin(BLYNK_AUTH_TOKEN, ssid, pass);

  initializeTrafficLights();

  currentMode = NORMAL;
  currentPhase = PHASE_NS;
  phaseStartTime = millis();

  setPhase(currentPhase);
  Serial.println("System Ready - Normal Mode Active");
  delay(200);
}

void loop(){
  Blynk.run();          
  if (remoteOverrideEmergency && currentMode != EMERGENCY) {
    Serial.println("Remote override: Forcing Emergency Mode");
    sirenActive = true; 
    triggerEmergencyMode();
  }
  if (remoteOverrideNormal && currentMode == EMERGENCY) {
    Serial.println("Remote override: Forcing return to Normal Mode");
    returnToNormalMode();
    remoteOverrideNormal = false; 
  }

  // This now calls the new ADC-based detector
  processAudioFrame(); 

  if (currentMode == EMERGENCY) {
    runEmergencyCycle();
  } else {
    runNormalCycle();
  }

  delay(20);
}

BLYNK_WRITE(V10) { 
  int v = param.asInt();
  remoteOverrideEmergency = (v != 0);
  if (remoteOverrideEmergency) {
    Serial.println("V10: Remote Emergency ON");
    Blynk.virtualWrite(V1, 1); // show emergency LED ON
  } else {
    Serial.println("V10: Remote Emergency OFF");
    Blynk.virtualWrite(V1, (currentMode==EMERGENCY)?1:0);
  }
}

BLYNK_WRITE(V11) {
  int v = param.asInt();
  if (v != 0) {
    Serial.println("V11: Remote Force Normal received");
    remoteOverrideNormal = true;
    Blynk.virtualWrite(V1, 0);
  }
}

double computeMidBandRatio(){
  // placeholder left in case other code calls it
  return 0.0;
}

void detectSweep(double domFreq){
  // placeholder (not used)
}

void resetSweeps(){
  sweepState = 0;
  sweepStart = 0;
  weeCycles = 0;
  yelpCycles = 0;
}

void resetAllDetectionStates(){
  consecutiveDetections = 0;
  combined_matching = false;
  combined_match_start = 0;
  lastStrongFrame = millis();
  avgMag = 0.0;
  resetSweeps();
}

void runNormalCycle(){
  unsigned long now = millis();
  unsigned long elapsed = now - phaseStartTime;
  if (currentMode != NORMAL) return;

  // Stage A: after J2_DELAY, turn J2 green
  if (!j2Activated && elapsed >= J2_DELAY){
    Serial.print("Normal: J2 ");
    Serial.print((currentPhase==PHASE_NS) ? "NS" : "EW");
    Serial.println(" Green phase");
    if (currentPhase == PHASE_NS){
      setLane(2,1,0,1); setLane(2,2,1,0); setLane(2,3,0,1); setLane(2,4,1,0);
      Blynk.virtualWrite(V4, "J2 NS Green");
    } else {
      setLane(2,1,1,0); setLane(2,2,0,1); setLane(2,3,1,0); setLane(2,4,0,1);
      Blynk.virtualWrite(V4, "J2 EW Green");
    }
    j2Activated = true;
  }

  // Stage B: at NORMAL_GREEN_TIME, turn J1 red
  if (!j1TurnedRed && elapsed >= NORMAL_GREEN_TIME){
    Serial.print("Normal: J1 ");
    Serial.print((currentPhase==PHASE_NS) ? "NS" : "EW");
    Serial.println(" turning RED");
    setLane(1,1,1,0); setLane(1,2,1,0); setLane(1,3,1,0); setLane(1,4,1,0);
    Blynk.virtualWrite(V3, String((currentPhase==PHASE_NS) ? "J1 NS Red" : "J1 EW Red"));
    j1TurnedRed = true;
  }

  // Stage C: at NORMAL_GREEN_TIME + J2_DELAY, turn J2 red
  if (!j2TurnedRed && elapsed >= (NORMAL_GREEN_TIME + J2_DELAY)){
    Serial.print("Normal: J2 ");
    Serial.print((currentPhase==PHASE_NS) ? "NS" : "EW");
    Serial.println(" turning RED");
    setLane(2,1,1,0); setLane(2,2,1,0); setLane(2,3,1,0); setLane(2,4,1,0);
    Blynk.virtualWrite(V4, String((currentPhase==PHASE_NS) ? "J2 NS Red" : "J2 EW Red"));
    j2TurnedRed = true;
  }


  if (!bufferWaitDone && elapsed >= (NORMAL_GREEN_TIME + J2_DELAY + CLEAR_BUFFER)){
    Serial.println("Normal: Clearing traffic buffer complete - switching phase");
    allJunctionsRed();
    delay(TRANSITION_TIME);

    currentPhase = (currentPhase==PHASE_NS) ? PHASE_EW : PHASE_NS;

    j2Activated = false; j1TurnedRed = false; j2TurnedRed = false; bufferWaitDone = false;
    phaseStartTime = millis();
    setPhase(currentPhase);
  }
}

void triggerEmergencyMode(){
  currentMode = EMERGENCY;
  emergencyStartTime = millis();

  Serial.println(">>> EMERGENCY MODE ACTIVATED: Ambulance Detected <<<");

  Serial.println("Emergency: All lanes RED for clearing traffic");
  allJunctionsRed();
  delay(ALL_RED_TIME);

  Serial.print("Emergency: J1 Lane "); Serial.print(detectedLane); Serial.println(" set to GREEN for ambulance entry");
  setLaneGreen(1, detectedLane);
  Blynk.virtualWrite(V3, String("J1 Lane " + String(detectedLane) + " Green"));
  Blynk.virtualWrite(V1, 1); // Emergency active

  int destinationLane = mapLaneJ1ToJ2(detectedLane);

  Serial.print("Emergency: Waiting "); Serial.print(TRAVEL_TIME_J1_TO_J2/1000); Serial.println(" seconds for ambulance to reach J2");
  delay(TRAVEL_TIME_J1_TO_J2);

  Serial.print("Emergency: J2 Lane "); Serial.print(destinationLane); Serial.println(" set to GREEN for ambulance exit");
  setLaneGreen(2, destinationLane);
  Blynk.virtualWrite(V4, String("J2 Lane " + String(destinationLane) + " Green"));
  remoteOverrideEmergency = false;
}

void runEmergencyCycle(){
  unsigned long elapsed = millis() - emergencyStartTime;
  if (elapsed > (TRAVEL_TIME_J1_TO_J2 + EMERGENCY_GREEN_TIME)){
    if (!sirenActive){
      returnToNormalMode();
    }
  }
}

void returnToNormalMode(){
  Serial.println(">>> Ambulance Clear — Returning to Normal Mode <<<");
  allJunctionsRed();
  delay(ALL_RED_TIME);

  currentMode = NORMAL;
  currentPhase = PHASE_NS;

  j2Activated = false;
  j1TurnedRed = false;
  j2TurnedRed = false;
  bufferWaitDone = false;

  sirenActive = false;
  remoteOverrideNormal = false;
  remoteOverrideEmergency = false;
  resetAllDetectionStates();   
  resetSweeps();               

  phaseStartTime = millis();
  setPhase(currentPhase);

  // Update Blynk
  Blynk.virtualWrite(V1, 0); 
  Blynk.virtualWrite(V0, 0); 
  Blynk.virtualWrite(V3, "J1 Normal");
  Blynk.virtualWrite(V4, "J2 Normal");
}


int identifyLane(){
  // User provided placeholder earlier; returning 1 by default
  return 1;
}
int mapLaneJ1ToJ2(int j1Lane){
  return j1Lane;
}

void initializeTrafficLights(){
  pinMode(J1_L1_RED, OUTPUT); pinMode(J1_L1_GREEN, OUTPUT);
  pinMode(J1_L2_RED, OUTPUT); pinMode(J1_L2_GREEN, OUTPUT);
  pinMode(J1_L3_RED, OUTPUT); pinMode(J1_L3_GREEN, OUTPUT);
  pinMode(J1_L4_RED, OUTPUT); pinMode(J1_L4_GREEN, OUTPUT);

  pinMode(J2_L1_RED, OUTPUT); pinMode(J2_L1_GREEN, OUTPUT);
  pinMode(J2_L2_RED, OUTPUT); pinMode(J2_L2_GREEN, OUTPUT);
  pinMode(J2_L3_RED, OUTPUT); pinMode(J2_L3_GREEN, OUTPUT);
  pinMode(J2_L4_RED, OUTPUT); pinMode(J2_L4_GREEN, OUTPUT);

  allJunctionsRed();
}

void setPhase(Phase phase){
  j2Activated = false; j1TurnedRed = false; j2TurnedRed = false; bufferWaitDone = false;

  if (phase == PHASE_NS) {
    Serial.println("Normal: J1 NS Green phase");
    setLane(1,1,0,1); setLane(1,2,1,0); setLane(1,3,0,1); setLane(1,4,1,0);
    Blynk.virtualWrite(V2, "J1 NS Green");
    Blynk.virtualWrite(V3, "J1 NS Green");
  } else {
    Serial.println("Normal: J1 EW Green phase");
    setLane(1,1,1,0); setLane(1,2,0,1); setLane(1,3,1,0); setLane(1,4,0,1);
    Blynk.virtualWrite(V2, "J1 EW Green");
    Blynk.virtualWrite(V3, "J1 EW Green");
  }
  phaseStartTime = millis();
}

void setLane(int junction, int lane, int red, int green){
  int redPin=-1, greenPin=-1;
  if (junction==1){
    if (lane==1){ redPin=J1_L1_RED; greenPin=J1_L1_GREEN; }
    if (lane==2){ redPin=J1_L2_RED; greenPin=J1_L2_GREEN; }
    if (lane==3){ redPin=J1_L3_RED; greenPin=J1_L3_GREEN; }
    if (lane==4){ redPin=J1_L4_RED; greenPin=J1_L4_GREEN; }
  } else {
    if (lane==1){ redPin=J2_L1_RED; greenPin=J2_L1_GREEN; }
    if (lane==2){ redPin=J2_L2_RED; greenPin=J2_L2_GREEN; }
    if (lane==3){ redPin=J2_L3_RED; greenPin=J2_L3_GREEN; }
    if (lane==4){ redPin=J2_L4_RED; greenPin=J2_L4_GREEN; }
  }
  if (redPin>=0 && greenPin>=0){
    digitalWrite(redPin, red);
    digitalWrite(greenPin, green);
  }
}

void setLaneGreen(int junction, int lane){
  for (int l=1; l<=4; ++l){
    if (l==lane) setLane(junction, l, 0, 1);
    else setLane(junction, l, 1, 0);
  }
}

void allJunctionsRed(){
  for (int j=1; j<=2; ++j) for (int l=1; l<=4; ++l) setLane(j,l,1,0);
}
