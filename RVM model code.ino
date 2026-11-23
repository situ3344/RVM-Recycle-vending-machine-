#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Stepper.h>
#include <Servo.h>

LiquidCrystal_I2C lcd(0x27, 16, 2);

const int STEPS_PER_REVOLUTION = 2048;
const int REWARD_IN1 = 7, REWARD_IN2 = 8, REWARD_IN3 = 11, REWARD_IN4 = 12;
Stepper rewardStepper(STEPS_PER_REVOLUTION, REWARD_IN4, REWARD_IN2, REWARD_IN3, REWARD_IN1);
const int REWARD_STEPS = STEPS_PER_REVOLUTION / 3;
const int REWARD_MOTOR_RPM = 15;
const unsigned long REWARD_TIMEOUT = 500;

const int trigPin = 9, echoPin = 10, rewardTrigPin = A0, rewardEchoPin = A1;
const float REWARD_DETECT_DISTANCE = 5.0, REWARD_PRESENT_DISTANCE = 10.0;

const int coinServoPin = 5;
Servo coinServo;
const int COIN_SERVO_CLOSED_ANGLE = 180, COIN_SERVO_OPEN_ANGLE = 10;

const int pickupButtonPin = 13;
const int CHOCOLATE_THRESHOLD = 8;
const unsigned long DOUBLE_TAP_WINDOW = 400;

const int buzzerPin = 6, bottleLedPin = 2, dispensingLedPin = 3, rewardLedPin = 4;

const int DEBOUNCE_COUNT = 3;
int inRangeStreak = 0, outRangeStreak = 0;
int bottleCount = 0;
bool bottleDetected = false;

byte smiley[8] = { B00000, B01010, B01010, B00000, B00000, B10001, B01110, B00000 };

void showLCD(String line0, int col0, String line1, int col1) {
  lcd.clear();
  lcd.setCursor(col0, 0); lcd.print(line0);
  lcd.setCursor(col1, 1); lcd.print(line1);
}

void beep(int ms) { tone(buzzerPin, 1000); delay(ms); noTone(buzzerPin); }

void confirmBeeps() { for (int i = 0; i < 2; i++) { beep(150); delay(100); } }

float readDistance(int trig, int echo) {
  digitalWrite(trig, LOW); delayMicroseconds(2);
  digitalWrite(trig, HIGH); delayMicroseconds(10);
  digitalWrite(trig, LOW);
  long d = pulseIn(echo, HIGH, 20000);
  if (d == 0) return -1;
  return d * 0.0343 / 2.0;
}

void releaseRewardMotor() {
  digitalWrite(REWARD_IN1, LOW); digitalWrite(REWARD_IN2, LOW);
  digitalWrite(REWARD_IN3, LOW); digitalWrite(REWARD_IN4, LOW);
}

int detectTapCount() {
  if (digitalRead(pickupButtonPin) != LOW) return 0;
  delay(30);
  if (digitalRead(pickupButtonPin) != LOW) return 0;
  while (digitalRead(pickupButtonPin) == LOW) delay(10);

  unsigned long releaseTime = millis();
  while (millis() - releaseTime < DOUBLE_TAP_WINDOW) {
    if (digitalRead(pickupButtonPin) == LOW) {
      delay(30);
      if (digitalRead(pickupButtonPin) == LOW) {
        while (digitalRead(pickupButtonPin) == LOW) delay(10);
        return 2;
      }
    }
  }
  return 1;
}

void showThankYouScreen() {
  lcd.clear();
  lcd.setCursor(2, 0); lcd.print("Thank You!");
  lcd.setCursor(7, 1); lcd.write(byte(0));
  delay(3000);
}

void dispenseCoin() {
  digitalWrite(dispensingLedPin, HIGH);
  showLCD("Dispensing...", 1, "Your Coin", 3);
  beep(200);

  coinServo.attach(coinServoPin);
  coinServo.write(COIN_SERVO_OPEN_ANGLE);
  delay(500);
  coinServo.write(COIN_SERVO_CLOSED_ANGLE);
  delay(300);
  coinServo.detach();
  digitalWrite(dispensingLedPin, LOW);

  digitalWrite(rewardLedPin, HIGH);
  showLCD("Take Your", 1, "Coin Below", 2);
  waitForRewardPickup();
  digitalWrite(rewardLedPin, LOW);

  showThankYouScreen();
  bottleCount = 0;
  digitalWrite(bottleLedPin, LOW);
}

bool dispenseReward() {
  rewardStepper.setSpeed(REWARD_MOTOR_RPM);
  bool detected = false;
  const int CHUNK_STEPS = 32;
  int stepsDone = 0;

  while (stepsDone < REWARD_STEPS) {
    int thisChunk = min(CHUNK_STEPS, REWARD_STEPS - stepsDone);
    rewardStepper.step(thisChunk);
    stepsDone += thisChunk;
    if (!detected) {
      float d = readDistance(rewardTrigPin, rewardEchoPin);
      if (d > 0 && d <= REWARD_DETECT_DISTANCE) detected = true;
    }
  }

  unsigned long startTime = millis();
  while (!detected && millis() - startTime < REWARD_TIMEOUT) {
    float d = readDistance(rewardTrigPin, rewardEchoPin);
    if (d > 0 && d <= REWARD_DETECT_DISTANCE) { detected = true; break; }
    delay(20);
  }

  rewardStepper.step(-REWARD_STEPS);
  releaseRewardMotor();
  return detected;
}

void waitForRewardPickup() {
  while (true) {
    float d = readDistance(rewardTrigPin, rewardEchoPin);
    bool gone = (d <= 0 || d > REWARD_PRESENT_DISTANCE);
    if (gone) {
      delay(150);
      float d2 = readDistance(rewardTrigPin, rewardEchoPin);
      if (d2 <= 0 || d2 > REWARD_PRESENT_DISTANCE) break;
    }
    delay(100);
  }
}

void handleChocolateDispense() {
  digitalWrite(dispensingLedPin, HIGH);
  showLCD("Dispensing...", 1, "Your Reward", 2);
  bool rewardOK = dispenseReward();
  digitalWrite(dispensingLedPin, LOW);

  if (rewardOK) {
    confirmBeeps();
    digitalWrite(rewardLedPin, HIGH);
    showLCD("Take Your", 1, "Reward Below", 1);
    waitForRewardPickup();
    digitalWrite(rewardLedPin, LOW);
    showThankYouScreen();
  } else {
    showLCD("Dispense Error", 0, "Check Rewards", 1);
    delay(3000);
  }

  bottleCount = 0;
  digitalWrite(bottleLedPin, LOW);
}

void showWelcomeScreen() {
  showLCD("Welcome to.....", 0, "", 0); delay(1500);
  showLCD("Reverse Vending", 0, "Machine", 4); delay(2000);
  showLCD("Waiting for a", 1, "bottle........", 1);
}

void setup() {
  pinMode(trigPin, OUTPUT); pinMode(echoPin, INPUT);
  pinMode(rewardTrigPin, OUTPUT); pinMode(rewardEchoPin, INPUT);

  pinMode(buzzerPin, OUTPUT); digitalWrite(buzzerPin, LOW);

  int leds[] = { bottleLedPin, dispensingLedPin, rewardLedPin };
  for (int i = 0; i < 3; i++) { pinMode(leds[i], OUTPUT); digitalWrite(leds[i], LOW); }

  pinMode(pickupButtonPin, INPUT_PULLUP);

  lcd.init();
  lcd.backlight();
  lcd.createChar(0, smiley);

  coinServo.attach(coinServoPin);
  coinServo.write(COIN_SERVO_CLOSED_ANGLE);
  delay(300);
  coinServo.detach();

  showWelcomeScreen();
}

void loop() {
  float distance = readDistance(trigPin, echoPin);

  bool inRange = (distance >= 5 && distance <= 10);
  if (inRange) { inRangeStreak++; outRangeStreak = 0; }
  else         { outRangeStreak++; inRangeStreak = 0; }

  if (inRangeStreak >= DEBOUNCE_COUNT && !bottleDetected) {
    bottleDetected = true;
    bottleCount++;
    digitalWrite(bottleLedPin, HIGH);
    beep(200);

    showLCD("Bottle Count:", 0, String(bottleCount), 0);
    delay(1500);

    if (bottleCount == CHOCOLATE_THRESHOLD) {
      showLCD(String(CHOCOLATE_THRESHOLD) + " Bottles!", 2, "Choc Unlocked!", 1);
      delay(2000);
    }

    if (bottleCount > 10) bottleCount = 10;

    if (bottleCount >= 5) {
      if (bottleCount >= CHOCOLATE_THRESHOLD) showLCD("1x=Coin 2x=Choc", 0, "Press to Claim", 0);
      else showLCD("Press 1x=Coin", 0, String(CHOCOLATE_THRESHOLD - bottleCount) + " more for Choc", 0);
    }
  }

  if (bottleCount >= 5) {
    digitalWrite(rewardLedPin, HIGH);
    int taps = detectTapCount();

    if (taps == 1) {
      digitalWrite(rewardLedPin, LOW);
      dispenseCoin();
      showWelcomeScreen();
    } else if (taps == 2) {
      digitalWrite(rewardLedPin, LOW);
      if (bottleCount >= CHOCOLATE_THRESHOLD) { handleChocolateDispense(); showWelcomeScreen(); }
      else { showLCD("Need " + String(CHOCOLATE_THRESHOLD) + "+ for", 2, "Chocolate", 3); delay(2000); }
    }
  }

  if (outRangeStreak >= DEBOUNCE_COUNT && bottleDetected) {
    digitalWrite(bottleLedPin, LOW);
    bottleDetected = false;
  }

  delay(100);
}
