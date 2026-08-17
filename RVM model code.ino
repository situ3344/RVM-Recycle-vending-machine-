#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Stepper.h>
#include <Servo.h>

//========================================================
// LCD
//========================================================
LiquidCrystal_I2C lcd(0x27, 16, 2);

//========================================================
// Reward Dispenser Stepper (rack and pinion)
// 28BYJ-48 + ULN2003 driver board.
// IN1=7, IN3=11, IN2=8, IN4=12 (Stepper library coil order: 1,3,2,4)
//========================================================
const int STEPS_PER_REVOLUTION = 2048;
const int REWARD_IN1 = 7;
const int REWARD_IN2 = 8;
const int REWARD_IN3 = 11;
const int REWARD_IN4 = 12;
Stepper rewardStepper(STEPS_PER_REVOLUTION, REWARD_IN1, REWARD_IN3, REWARD_IN2, REWARD_IN4);

const int REWARD_STEPS = STEPS_PER_REVOLUTION / 2; // rack only needs a half turn per item
const int REWARD_MOTOR_RPM = 15;                   // higher = faster, but can stall under load -- tune this
const unsigned long REWARD_TIMEOUT = 500;          // ms to wait for the reward to drop after pushing

//========================================================
// Ultrasonic Sensors
//========================================================
const int trigPin = 9;         // bottle sensor (just detects/counts now, no gate motor)
const int echoPin = 10;
const int rewardTrigPin = A0;  // reward chute sensor
const int rewardEchoPin = A1;

const float REWARD_DETECT_DISTANCE = 5.0;   // cm -- catches the reward passing under the sensor as it falls
const float REWARD_PRESENT_DISTANCE = 10.0; // cm -- reward resting in the tray; MEASURE with sensor_diagnostic.ino and adjust

//========================================================
// Coin Dispenser (servo)
//========================================================
const int coinServoPin = 5;
Servo coinServo;
const int COIN_SERVO_CLOSED_ANGLE = 180 ;
const int COIN_SERVO_OPEN_ANGLE = 10; // adjust to match your gate's actual open position

//========================================================
// Reward Button
// A single press claims whatever reward is currently unlocked:
//  - 5-9 bottles  -> claims a coin
//  - 10+ bottles  -> claims chocolate instead
// Both dispensers share the same reward-chute sensor to confirm the
// item was actually taken, so this button only has one job now: claim.
//========================================================
const int pickupButtonPin = 13;

//========================================================
// Buzzer & LEDs
//========================================================
const int buzzerPin = 6;
const int bottleLedPin = 2;     // on while a bottle is currently detected
const int dispensingLedPin = 3; // on while the reward motor is running
const int rewardLedPin = 4;     // on while the reward is waiting to be collected

//========================================================
// Bottle Detection Debounce
// Requires this many consecutive 100ms readings before flipping state.
//========================================================
const int DEBOUNCE_COUNT = 3;
int inRangeStreak = 0;
int outRangeStreak = 0;

//========================================================
// State
//========================================================
int bottleCount = 0;
bool bottleDetected = false;

byte smiley[8] = {
  B00000, B01010, B01010, B00000,
  B00000, B10001, B01110, B00000
};

//========================================================
// Helpers
//========================================================

// Show two lines of text at given columns, clearing the screen first.
void showLCD(String line0, int col0, String line1, int col1)
{
  lcd.clear();
  lcd.setCursor(col0, 0);
  lcd.print(line0);
  lcd.setCursor(col1, 1);
  lcd.print(line1);
}

// Single beep of a given length.
void beep(int ms)
{
  tone(buzzerPin, 1000);
  delay(ms);
  noTone(buzzerPin);
}

// Two short beeps -- just enough to get attention.
void confirmBeeps()
{
  for (int i = 0; i < 2; i++)
  {
    beep(150);
    delay(100);
  }
}

// Trigger + read one ultrasonic sensor, returns distance in cm (-1 if no echo).
float readDistance(int trig, int echo)
{
  digitalWrite(trig, LOW);
  delayMicroseconds(2);
  digitalWrite(trig, HIGH);
  delayMicroseconds(10);
  digitalWrite(trig, LOW);
  long d = pulseIn(echo, HIGH, 20000); // 20ms timeout ~ 340cm max
  if (d == 0) return -1;
  return d * 0.0343 / 2.0;
}

// Cuts power to all 4 coil pins so the motor doesn't sit there drawing
// current (and heating up) between dispenses. The Stepper library leaves
// the last-used pins energized after step() finishes, so this has to be
// done manually.
void releaseRewardMotor()
{
  digitalWrite(REWARD_IN1, LOW);
  digitalWrite(REWARD_IN2, LOW);
  digitalWrite(REWARD_IN3, LOW);
  digitalWrite(REWARD_IN4, LOW);
}

// Non-blocking check: did the button just get pressed and released?
// Used to detect the "claim my reward" press without freezing loop().
bool buttonTapped()
{
  if (digitalRead(pickupButtonPin) == LOW)
  {
    delay(30); // debounce
    if (digitalRead(pickupButtonPin) == LOW)
    {
      while (digitalRead(pickupButtonPin) == LOW) { delay(10); } // wait for release
      return true;
    }
  }
  return false;
}

// Shared "Thank You!" screen used after either dispenser.
void showThankYouScreen()
{
  Serial.println("Displaying Thank You");
  lcd.clear();
  lcd.setCursor(2, 0);
  lcd.print("Thank You!");
  lcd.setCursor(7, 1);
  lcd.write(byte(0)); // smiley
  delay(3000);
}

//========================================================
// Coin Dispensing (claimed with 5-9 bottles)
//========================================================
void dispenseCoin()
{
  Serial.println("Dispensing Coin...");
  digitalWrite(dispensingLedPin, HIGH);
  showLCD("Dispensing...", 1, "Your Coin", 3);
  beep(200);

  coinServo.attach(coinServoPin); // wake it back up -- it was detached after the last dispense
  coinServo.write(COIN_SERVO_OPEN_ANGLE);
  delay(500);
  coinServo.write(COIN_SERVO_CLOSED_ANGLE);
  delay(300);           // give it time to actually reach the closed angle
  coinServo.detach();   // stop sending PWM -- servo goes idle/off until next use

  digitalWrite(dispensingLedPin, LOW);

  // The coin lands in the same tray as the chocolate, so the same
  // sensor that confirms chocolate pickup confirms this too.
  digitalWrite(rewardLedPin, HIGH);
  showLCD("Take Your", 1, "Coin Below", 2);
  waitForRewardPickup();
  digitalWrite(rewardLedPin, LOW);

  showThankYouScreen();

  bottleCount = 0;
  digitalWrite(bottleLedPin, LOW);
  Serial.println("Counter Reset");
}

//========================================================
// Reward Dispensing
//========================================================

// Pushes the rack forward, checks for the reward, then always returns
// the rack to its home position -- success or not.
bool dispenseReward()
{
  Serial.println("Rotating dispenser forward...");
  rewardStepper.setSpeed(REWARD_MOTOR_RPM);

  bool detected = false;
  const int CHUNK_STEPS = 32; // small enough to poll the sensor frequently while still moving
  int stepsDone = 0;

  Serial.println("Checking sensor for reward while pushing...");
  while (stepsDone < REWARD_STEPS)
  {
    int thisChunk = min(CHUNK_STEPS, REWARD_STEPS - stepsDone);
    rewardStepper.step(thisChunk);
    stepsDone += thisChunk;

    if (!detected)
    {
      float d = readDistance(rewardTrigPin, rewardEchoPin);
      if (d > 0 && d <= REWARD_DETECT_DISTANCE) detected = true;
    }
  }

  // Keep checking briefly after the push finishes too, in case it fell late.
  unsigned long startTime = millis();
  while (!detected && millis() - startTime < REWARD_TIMEOUT)
  {
    float d = readDistance(rewardTrigPin, rewardEchoPin);
    if (d > 0 && d <= REWARD_DETECT_DISTANCE) { detected = true; break; }
    delay(20);
  }

  Serial.println("Returning dispenser to home position...");
  rewardStepper.step(-REWARD_STEPS);
  releaseRewardMotor();

  Serial.println(detected ? "Reward Detected - Dispense OK"
                           : "WARNING: No reward detected - possible jam/empty");
  return detected;
}

// Blocks until the reward is no longer sitting in the tray.
void waitForRewardPickup()
{
  Serial.println("Waiting for reward to be collected...");
  while (true)
  {
    float d = readDistance(rewardTrigPin, rewardEchoPin);
    bool gone = (d <= 0 || d > REWARD_PRESENT_DISTANCE);

    if (gone)
    {
      delay(150); // confirm it wasn't just a noisy reading
      float d2 = readDistance(rewardTrigPin, rewardEchoPin);
      if (d2 <= 0 || d2 > REWARD_PRESENT_DISTANCE) break;
    }
    delay(100);
  }
  Serial.println("Reward Collected");
}

// Runs the whole chocolate sequence (claimed with 10+ bottles).
void handleChocolateDispense()
{
  Serial.println("Dispensing Chocolate...");

  digitalWrite(dispensingLedPin, HIGH);
  showLCD("Dispensing...", 1, "Your Reward", 2);

  bool rewardOK = dispenseReward();
  digitalWrite(dispensingLedPin, LOW);

  if (rewardOK)
  {
    confirmBeeps();

    digitalWrite(rewardLedPin, HIGH);
    showLCD("Take Your", 1, "Reward Below", 1);
    waitForRewardPickup();
    digitalWrite(rewardLedPin, LOW);

    showThankYouScreen();
  }
  else
  {
    Serial.println("Displaying Dispense Error");
    showLCD("Dispense Error", 0, "Check Rewards", 1);
    delay(3000);
  }

  bottleCount = 0;
  digitalWrite(bottleLedPin, LOW);
  Serial.println("Counter Reset");
}

//========================================================
// Idle Screens
//========================================================
void showWelcomeScreen()
{
  showLCD("Welcome to", 3, "Reverse Machine", 0);
  Serial.println("Welcome to Reverse Machine");
  delay(3000);

  showLCD("Waiting for a", 1, "bottle........", 1);
  Serial.println("Waiting for bottle...");
}

//========================================================
// Setup
//========================================================
void setup()
{
  Serial.begin(9600);

  pinMode(trigPin, OUTPUT);
  pinMode(echoPin, INPUT);
  pinMode(rewardTrigPin, OUTPUT);
  pinMode(rewardEchoPin, INPUT);

  pinMode(buzzerPin, OUTPUT);
  digitalWrite(buzzerPin, LOW);

  pinMode(bottleLedPin, OUTPUT);
  pinMode(dispensingLedPin, OUTPUT);
  pinMode(rewardLedPin, OUTPUT);
  digitalWrite(bottleLedPin, LOW);
  digitalWrite(dispensingLedPin, LOW);
  digitalWrite(rewardLedPin, LOW);

  pinMode(pickupButtonPin, INPUT_PULLUP);

  lcd.init();
  lcd.backlight();
  lcd.createChar(0, smiley);

  coinServo.attach(coinServoPin);
  coinServo.write(COIN_SERVO_CLOSED_ANGLE);
  delay(300);          // give it time to actually reach the closed angle
  coinServo.detach();  // idle until the first coin dispense re-attaches it

  Serial.println("=====================================");
  Serial.println(" Reverse Vending Machine Started");
  Serial.println("=====================================");

  showWelcomeScreen();
}

//========================================================
// Main Loop
//========================================================
void loop()
{
  float distance = readDistance(trigPin, echoPin);
  Serial.print("Distance: ");
  Serial.print(distance);
  Serial.println(" cm");

  // ---- Debounce tracking ----
  bool inRange = (distance >= 5 && distance <= 10);
  if (inRange) { inRangeStreak++; outRangeStreak = 0; }
  else         { outRangeStreak++; inRangeStreak = 0; }

  // ---- New bottle detected ----
  if (inRangeStreak >= DEBOUNCE_COUNT && !bottleDetected)
  {
    bottleDetected = true;
    bottleCount++;
    digitalWrite(bottleLedPin, HIGH);
    beep(200);

    Serial.println("-------------------------------------");
    Serial.print("Bottle Detected! Count = ");
    Serial.println(bottleCount);

    showLCD("Bottle Count:", 0, String(bottleCount), 0);
    delay(1500); // let the count actually be seen

    if (bottleCount == 5)
    {
      // Just crossed the reward threshold -- let them know they can
      // claim a coin now, or keep going for chocolate.
      showLCD("5+ Bottles!", 2, "Press to Claim", 0);
      delay(2000);
    }

    if (bottleCount == 10)
    {
      // Chocolate is now unlocked -- next press claims that instead.
      showLCD("10 Bottles!", 2, "Choc Unlocked!", 1);
      delay(2000);
    }

    if (bottleCount > 10) bottleCount = 10; // cap at the top reward tier
  }

  // ---- Claim reward (single reward per session) ----
  // One press claims whatever's unlocked: coin from 5, chocolate from 10.
  if (bottleCount >= 5)
  {
    digitalWrite(rewardLedPin, HIGH); // reward available, waiting to be claimed

    if (buttonTapped())
    {
      digitalWrite(rewardLedPin, LOW);

      if (bottleCount >= 10)
      {
        handleChocolateDispense(); // dispenses and resets the counter itself
      }
      else
      {
        dispenseCoin(); // dispenses and resets the counter itself
      }

      showWelcomeScreen();
    }
  }

  // ---- Bottle removed ----
  if (outRangeStreak >= DEBOUNCE_COUNT && bottleDetected)
  {
    Serial.println("Bottle Removed - Ready for Next Bottle\n");
    digitalWrite(bottleLedPin, LOW);
    bottleDetected = false;
  }

  delay(100); // ~60ms minimum needed between HC-SR04 pulses
}
