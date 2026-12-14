#include <Arduino.h>
#include <Adafruit_TinyUSB.h>
#include <Wire.h>
#include <RTClib.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "timers.h"

#define BUTTON_PIN D1

RTC_DS3231 rtc;

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

struct RTCData
{
  uint8_t hours;
  uint8_t minutes;
  uint8_t seconds;
};
bool is12HourFormat = false;
QueueHandle_t modeQueue;
QueueHandle_t rtcQueue;

SemaphoreHandle_t i2cMutex;
TaskHandle_t displayTaskHandle = NULL;
TimerHandle_t myTimer;
TaskHandle_t timerTaskHandle = NULL;

TimerHandle_t inactivityTimer;

#define INACTIVITY_TIMEOUT pdMS_TO_TICKS(5000)
bool displaySleeping = false;
#define EVT_RTC_UPDATE (1UL << 0)
#define EVT_BUTTON_PRESS (1UL << 1)
#define EVT_INACTIVITY (1UL << 2)

void rtcTask(void *pvParameters)
{
  while (1)
  {

    if (xSemaphoreTake(i2cMutex, portMAX_DELAY) == pdTRUE)
    {
      DateTime now = rtc.now();
      xSemaphoreGive(i2cMutex);

      RTCData currentTime;
      currentTime.hours = now.hour();
      currentTime.minutes = now.minute();
      currentTime.seconds = now.second();

      xQueueOverwrite(rtcQueue, &currentTime);
      xTaskNotify(displayTaskHandle, EVT_RTC_UPDATE, eSetBits);
    }

    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

void displayTask(void *pvParameters)
{
  RTCData receivedTime = {};
  bool haveTime = false;
  bool display12Hour = false;

  while (1)
  {
    uint32_t events = 0;
    xTaskNotifyWait(0, 0xFFFFFFFFUL, &events, portMAX_DELAY);
    if (events & EVT_INACTIVITY)
    {
      if (!displaySleeping)
      {
        displaySleeping = true;
        if (xSemaphoreTake(i2cMutex, portMAX_DELAY) == pdTRUE)
        {
          display.ssd1306_command(SSD1306_DISPLAYOFF);
          xSemaphoreGive(i2cMutex);
        }
        Serial.println("OLED entered deepSleep");
      }
    }

    if (events & EVT_BUTTON_PRESS)
    {
      if (displaySleeping)
      {
        if (xSemaphoreTake(i2cMutex, portMAX_DELAY) == pdTRUE)
        {
          display.ssd1306_command(SSD1306_DISPLAYON);
          xSemaphoreGive(i2cMutex);
        }
        displaySleeping = false;
        Serial.println("OLED woke up");
      }
    }
    if (events & EVT_RTC_UPDATE)
    { // 1. Wait for new RTC data
      if (xQueueReceive(rtcQueue, &receivedTime, 0) == pdTRUE)
      {

        haveTime = true;
      }
    }

    if (events & EVT_BUTTON_PRESS)
    { // 2. Check whether display mode changed
      xQueueReceive(modeQueue, &display12Hour, 0);
    }

    if (!haveTime || displaySleeping)
    {
      continue;
    }

    // 3. Convert hour if 12-hour format is selected
    int displayHour = receivedTime.hours;

    if (display12Hour)
    {
      displayHour = receivedTime.hours % 12;

      if (displayHour == 0)
      {
        displayHour = 12;
      }
    }

    // 4. Acquire I2C mutex before accessing OLED
    if (xSemaphoreTake(i2cMutex, portMAX_DELAY) == pdTRUE)
    {
      display.clearDisplay();

      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE);
      display.setCursor(0, 0);

      if (display12Hour)
        display.println("12-HOUR FORMAT");
      else
        display.println("24-HOUR FORMAT");

      display.setTextSize(2);
      display.setCursor(10, 20);

      if (displayHour < 10)
        display.print("0");

      display.print(displayHour);
      display.print(":");

      if (receivedTime.minutes < 10)
        display.print("0");

      display.print(receivedTime.minutes);
      display.print(":");

      if (receivedTime.seconds < 10)
        display.print("0");

      display.print(receivedTime.seconds);

      if (display12Hour)
      {
        display.setTextSize(1);
        display.setCursor(10, 50);

        if (receivedTime.hours < 12)
          display.print("AM");
        else
          display.print("PM");
      }

      display.display();

      // 5. Release mutex
      xSemaphoreGive(i2cMutex);
    }
  }
}

void buttonTask(void *pvParameters)
{
  int buttonState = HIGH;
  int lastButtonReading = HIGH;

  unsigned long lastDebounceTime = 0;
  const unsigned long debounceDelay = 30;

  while (1)
  {
    int reading = digitalRead(BUTTON_PIN);

    if (reading != lastButtonReading)
    {
      lastDebounceTime = millis();
    }

    if ((millis() - lastDebounceTime) > debounceDelay)
    {
      if (reading != buttonState)
      {
        buttonState = reading;
        if (buttonState == LOW)
        {
          is12HourFormat = !is12HourFormat;

          xQueueOverwrite(modeQueue, &is12HourFormat);
          xTaskNotify(displayTaskHandle, EVT_BUTTON_PRESS, eSetBits);

          if (xTimerReset(inactivityTimer, 0) == pdPASS)
          {
            Serial.println("Inactivity timer reset!");
          }
          else
          {
            Serial.println("Timer reset command failed!");
          }
        }
      }
    }
    lastButtonReading = reading;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

void myTimerCallback(TimerHandle_t xTimer)
{
  xTaskNotifyGive(timerTaskHandle);
}

void timerTask(void *pvParameters)
{
  while (1)
  {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    Serial.println("Timer task received notification");
  }
}

void timerControlTask(void *pvParameters)
{
  vTaskDelay(pdMS_TO_TICKS(5000));

  if (xTimerReset(myTimer, 0) == pdPASS)
  {
    Serial.println("Timer reset command accepted!");
  }

  while (1)
  {
    vTaskDelay(portMAX_DELAY);
  }
}

void inactivityTimerCallback(TimerHandle_t xTimer)
{
  xTaskNotify(displayTaskHandle, EVT_INACTIVITY, eSetBits);
}

void setup()
{
  Serial.begin(115200);
  while (!Serial)
  {
    // Wait for Serial connection
  }
  delay(1000);

  pinMode(BUTTON_PIN, INPUT_PULLUP);

  Wire.begin();
  // Serial.println("Scanning I2C devices...");

  // for (uint8_t address = 1; address < 127; address++)
  // {
  //   Wire.beginTransmission(address);
  //   if (Wire.endTransmission() == 0)
  //   {
  //     Serial.print("Found device: 0x");
  //     Serial.println(address, HEX);
  //   }
  // }

  if (!rtc.begin())
  {
    Serial.println("RTC not found");
    while (1)
      ;
  }

  Serial.println("RTC initialized");

  if (rtc.lostPower())
  {
    Serial.println("RTC lost power time setting needed");
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
  }
  else
  {
    Serial.println("RTC time is retained");
  }

  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C))
  {
    Serial.println("Oled ainitialization failed");
    while (1)
      ;
  }
  Serial.println("Oled initialized");

  rtcQueue = xQueueCreate(1, sizeof(RTCData));
  if (rtcQueue == NULL)
  {
    Serial.println("Queue creation failed ");
    while (1)
      ;
  }

  modeQueue = xQueueCreate(1, sizeof(bool));
  if (modeQueue == NULL)
  {
    Serial.println("Mode queue creation failed!");
    while (1)
      ;
  }

  xQueueOverwrite(modeQueue, &is12HourFormat);

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);

  display.println("FreeRTOS Project");
  display.println("RTC: Connected");
  display.println("OLED: Connected");

  display.display();

  // DateTime now = rtc.now();
  // Serial.print("Time: ");
  // Serial.println(now.hour());
  // Serial.print(":");
  // Serial.print(now.minute());
  // Serial.print(":");
  // Serial.println(now.second());

  // display.clearDisplay();
  // display.setTextSize(2);
  // display.setTextColor(SSD1306_WHITE);
  // display.setCursor(10, 20);

  // display.print(now.hour());
  // display.print(":");
  // display.print(now.minute());
  // display.print(":");
  // display.print(now.second());
  // display.display();
  // myQueue = xQueueCreate(5, sizeof(RTCData));

  i2cMutex = xSemaphoreCreateMutex();

  if (i2cMutex == NULL)
  {
    Serial.println("Mutex creation failed!");
    while (1)
      ;
  }

  inactivityTimer = xTimerCreate("InactivityTimer", INACTIVITY_TIMEOUT, pdFALSE, 0, inactivityTimerCallback);

  if (inactivityTimer == NULL)
  {
    Serial.println("Inactivity timer creation failed!");
    while (1)
      ;
  }

  if (xTimerStart(inactivityTimer, 0) != pdPASS)
  {
    Serial.println("Inactivity timer start failed!");
  }

  xTaskCreate(timerTask, "Timer Task", 1024, NULL, 1, &timerTaskHandle);

  xTaskCreate(displayTask, "Display Task", 1024, NULL, 1, &displayTaskHandle);

  xTaskCreate(rtcTask, "RTC Task", 1024, NULL, 2, NULL);

  xTaskCreate(buttonTask, "Button Task", 1024, NULL, 1, NULL);

  xTaskCreate(timerControlTask, "Timer Control", 1024, NULL, 1, NULL);

  myTimer = xTimerCreate("MyTimer", pdMS_TO_TICKS(3000), pdFALSE, 0, myTimerCallback);

  if (myTimer == NULL)
  {
    Serial.println("Timer creation failed!");
    while (1)
      ;
  }

  if (xTimerStart(myTimer, 0) != pdPASS)
  {
    Serial.println("Timer start failed!");
  }

  Serial.println("FreeRTOS headers found!");
}

void loop()
{
}
