#include <Arduino.h>
#include <Adafruit_TinyUSB.h>
#include <Wire.h>
#include <RTClib.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "FreeRTOS.h"
#include "task.h"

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
QueueHandle_t myQueue;

SemaphoreHandle_t i2cMutex;
TaskHandle_t displayTaskHandle = NULL;

void myTask(void *pvParameters)
{
  while (1)
  {
    Serial.println("Hello from FreeRtos!");
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

void secondTask(void *pvParameters)
{
  while (1)
  {
    Serial.println("Hello from Second task!");
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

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
      xTaskNotifyGive(displayTaskHandle);
    }

    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

void displayTask(void *pvParameters)
{
  RTCData receivedTime = {};
  bool haveTime = false;
  bool display12Hour = true;

  while (1)
  {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    // 1. Wait for new RTC data
    if (xQueueReceive(rtcQueue, &receivedTime, 0) == pdTRUE)
    {

      haveTime = true;
    }
    // 2. Check whether display mode changed
    xQueueReceive(modeQueue, &display12Hour, 0);

    if (!haveTime)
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

    if ((lastDebounceTime - millis()) > debounceDelay)
    {
      if (reading != buttonState)
      {
        buttonState = reading;
        if (buttonState == LOW)
        {
          is12HourFormat = !is12HourFormat;

          xQueueOverwrite(modeQueue, &is12HourFormat);
          xTaskNotifyGive(displayTaskHandle);
        }
      }
    }
    lastButtonReading = reading;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

void senderTask(void *pvParameters)
{
  RTCData currentTime;
  while (1)
  {
    currentTime.hours = 22;
    currentTime.minutes = 30;
    currentTime.seconds = 45;
    xQueueSend(myQueue, &currentTime, portMAX_DELAY);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

void receiverTask(void *pvParameters)
{
  RTCData receivedTime;

  while (1)
  {
    xQueueReceive(myQueue, &receivedTime, portMAX_DELAY);
    Serial.print("Time: ");

    Serial.print(receivedTime.hours);
    Serial.print(":");

    Serial.print(receivedTime.minutes);
    Serial.print(":");

    Serial.println(receivedTime.seconds);
  }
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

  // xTaskCreate(myTask,   // Task function
  //             "MyTask", // Task name
  //             1024,     // Stack size
  //             NULL,     // Parameters
  //             3,        // Priority
  //             NULL      // Task handle
  // );
  // xTaskCreate(secondTask,   // Task function
  //             "SecondTask", // Task name
  //             1024,         // Stack size
  //             NULL,         // Parameters
  //             1,            // Priority
  //             NULL          // Task handle
  // );

  i2cMutex = xSemaphoreCreateMutex();

  if (i2cMutex == NULL)
  {
    Serial.println("Mutex creation failed!");
    while (1)
      ;
  }

  xTaskCreate(rtcTask, "RTC Task", 1024, NULL, 2, NULL);

  xTaskCreate(displayTask, "Display Task", 1024, NULL, 1, &displayTaskHandle);
  xTaskCreate(buttonTask, "Button Task", 1024, NULL, 1, NULL);

  // xTaskCreate(senderTask, "Sender", 1024, NULL, 1, NULL);
  // xTaskCreate(receiverTask, "Receiver", 1024, NULL, 1, NULL);

  Serial.println("FreeRTOS headers found!");
}

void loop()
{
}
