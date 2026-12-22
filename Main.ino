
#include <Arduino.h>
#include <Wire.h>
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>

#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ============================================================
// HARDWARE CONFIGURATION
// ============================================================

// I2C data pin connected to the SSD1306 OLED display.
constexpr uint8_t OLED_SDA  = 8;

// I2C clock pin connected to the SSD1306 OLED display.
constexpr uint8_t OLED_SCL  = 9;

// I2C slave address of the OLED display.
constexpr uint8_t OLED_ADDR = 0x3C;

// No dedicated hardware reset pin is connected.
// The display is initialized through the I2C interface.
constexpr int8_t OLED_RESET = -1;

// Initialize the SSD1306 display driver.
// Resolution: 128x64 pixels, I2C communication.
Adafruit_SSD1306 display(128, 64, &Wire, OLED_RESET);


// ============================================================
// LINUX HOST CONFIGURATION
// ============================================================

// Linux login credentials used by the automatic TTY
// authentication mechanism.
const char* LINUX_USER = "your_username";
const char* LINUX_PASS = "your_password";

// Linux block device monitored for disk I/O statistics.
// Must match the device name reported in /proc/diskstats.
const char* DISK_DEV  = "nvme0n1";

// Network interface monitored for RX/TX traffic.
// Must match the interface name reported in /proc/net/dev.
const char* NET_IFACE = "wlan0";


// ============================================================
// AUTHENTICATION STATE MACHINE
// ============================================================

// Defines the different stages of the Linux TTY login process.
//
// WAIT_LOGIN:
//   Waiting for the Linux login prompt.
//
// WAIT_PASSWORD:
//   Username has been submitted; waiting for password input.
//
// WAIT_SHELL:
//   Password has been submitted; waiting for shell readiness.
//
// LOGGED_IN:
//   Authentication completed and shell is ready for commands.
enum State {
  WAIT_LOGIN,
  WAIT_PASSWORD,
  WAIT_SHELL,
  LOGGED_IN
};

// Initial authentication state.
State currentState = WAIT_LOGIN;


// ============================================================
// SERIAL COMMUNICATION VARIABLES
// ============================================================

// Stores incoming UART data until a complete line is received.
// Used to extract monitoring responses from the Linux terminal.
String rxLine;

// Rolling character buffer used to detect login and shell prompts.
// Keeping only the latest characters limits memory consumption.
String promptTail;

// Timestamp of password submission.
// Used by the shell initialization fallback mechanism.
unsigned long passwordSentAt = 0;


// ============================================================
// TIMING CONFIGURATION
// ============================================================

// Interval between consecutive Linux monitoring requests.
// Unit: milliseconds.
constexpr unsigned long QUERY_INTERVAL = 1500;

// Time interval between automatic OLED page transitions.
// Unit: milliseconds.
constexpr unsigned long PAGE_INTERVAL  = 10000;

// Timestamp of the last monitoring request.
unsigned long lastQueryTime  = 0;

// Timestamp of the last OLED page transition.
unsigned long lastPageSwitch = 0;

// Timestamp of the previous performance calculation.
unsigned long lastCalcTime   = 0;

// Active dashboard page.
// 0 = System status.
// 1 = Disk and network I/O.
uint8_t currentPage = 0;


// ============================================================
// SYSTEM MONITORING DATA
// ============================================================

// CPU temperature in degrees Celsius.
// "--" indicates that no valid measurement is available.
String cpuTemp  = "--";

// CPU utilization percentage.
String cpuUsage = "--";

// RAM utilization percentage.
String ramUsage = "--";

// System uptime formatted as hours and minutes.
String upTime   = "--";

// Disk read throughput.
String diskR_Speed   = "0 B/s";

// Disk write throughput.
String diskW_Speed   = "0 B/s";

// Network download throughput (received bytes).
String netDown_Speed = "0 B/s";

// Network upload throughput (transmitted bytes).
String netUp_Speed   = "0 B/s";


// ============================================================
// PERFORMANCE BASELINE COUNTERS
// ============================================================

// Previous cumulative CPU counters obtained from /proc/stat.
uint64_t prevCpuTotal = 0;
uint64_t prevCpuIdle  = 0;

// Previous cumulative disk read/write sector counters.
// Linux reports these counters in 512-byte sectors.
uint64_t prevDiskR = 0;
uint64_t prevDiskW = 0;

// Previous cumulative network RX/TX byte counters.
uint64_t prevNetRx = 0;
uint64_t prevNetTx = 0;

// Indicates whether a previous valid sample is available.
// The first sample initializes the baseline counters only.
bool havePreviousSample = false;


// ============================================================
// THROUGHPUT FORMATTING
// ============================================================

// Converts a throughput value from bytes per second
// into a human-readable string.
//
// Supported units:
//   B/s  = Bytes per second
//   KB/s = Kilobytes per second
//   MB/s = Megabytes per second
//   GB/s = Gigabytes per second
//
// Binary scaling (1024-based) is used for unit conversion.
//
// Parameter:
//   bytesPerSec - Throughput in bytes per second.
//
// Returns:
//   Formatted throughput value with the appropriate unit.
String formatSpeed(double bytesPerSec) {

  // Convert to gigabytes per second.
  if (bytesPerSec >= 1073741824.0)
    return String(bytesPerSec / 1073741824.0, 1) + " GB/s";

  // Convert to megabytes per second.
  if (bytesPerSec >= 1048576.0)
    return String(bytesPerSec / 1048576.0, 1) + " MB/s";

  // Convert to kilobytes per second.
  if (bytesPerSec >= 1024.0)
    return String(bytesPerSec / 1024.0, 0) + " KB/s";

  // Keep the value in bytes per second.
  // Round to the nearest integer.
  return String((unsigned long)(bytesPerSec + 0.5)) + " B/s";
}


// ============================================================
// OLED DISPLAY RENDERING
// ============================================================

// Initializes a standard dashboard frame.
//
// Parameters:
//   title  - Dashboard page title.
//   titleX - Horizontal position of the title.
//
// Draws the outer border, page title and separator line.
// All dashboard pages use this function for consistent layout.
void drawFrame(const char* title, int16_t titleX) {

  // Clear the previous framebuffer contents.
  display.clearDisplay();

  // Configure text rendering properties.
  display.setTextColor(SSD1306_WHITE);
  display.setTextWrap(false);
  display.setTextSize(1);

  // Draw the outer rounded rectangular border.
  display.drawRoundRect(0, 0, 128, 64, 2, SSD1306_WHITE);

  // Render the dashboard title.
  display.setCursor(titleX, 4);
  display.print(title);

  // Draw a horizontal separator below the title.
  display.drawFastHLine(2, 14, 124, SSD1306_WHITE);
}


// Renders a single metric row using a fixed label/value layout.
//
// Parameters:
//   y     - Vertical display coordinate.
//   label - Metric name.
//   value - Current metric value.
void drawMetricRow(uint8_t y, const char* label, const String& value) {

  // Render the metric label in the left column.
  display.setCursor(8, y);
  display.print(label);

  // Render the corresponding value in the right column.
  display.setCursor(62, y);
  display.print(value);
}


// ------------------------------------------------------------
// SYSTEM STATUS PAGE
// ------------------------------------------------------------

// Displays the main system monitoring information:
//
//   - CPU utilization.
//   - CPU temperature.
//   - RAM utilization.
//   - System uptime.
//
// CPU utilization and temperature share the same display row
// to make efficient use of the limited screen resolution.
void drawPageSystem() {

  // Initialize the page frame and title.
  drawFrame("SYSTEM STATUS", 26);

  // Render CPU metric label.
  display.setCursor(8, 20);
  display.print("CPU :");

  // Construct the CPU utilization and temperature string.
  String cpuStr = cpuUsage;

  // Append the percentage symbol when CPU data is available.
  if (cpuUsage != "--") cpuStr += "%";

  // Separate CPU utilization from temperature.
  cpuStr += " | ";

  // Append CPU temperature.
  cpuStr += cpuTemp;

  // Append Celsius unit when temperature is available.
  if (cpuTemp != "--") {
    cpuStr += "C";
  }

  // Render combined CPU information.
  display.setCursor(62, 20);
  display.print(cpuStr);

  // Construct the RAM utilization string.
  String ramStr = ramUsage;

  // Append percentage symbol when RAM data is available.
  if (ramUsage != "--") ramStr += "%";

  // Render RAM utilization.
  drawMetricRow(34, "RAM :", ramStr);

  // Render system uptime.
  drawMetricRow(48, "UP  :", upTime);

  // Transfer framebuffer contents to the physical OLED.
  display.display();
}


// ------------------------------------------------------------
// DISK AND NETWORK I/O PAGE
// ------------------------------------------------------------

// Displays current disk and network throughput:
//
//   - Disk read speed.
//   - Disk write speed.
//   - Network download speed.
//   - Network upload speed.
void drawPageIO() {

  // Initialize the page frame and title.
  drawFrame("I/O & NETWORK", 24);

  // Disk read throughput.
  drawMetricRow(18, "D-READ :", diskR_Speed);

  // Disk write throughput.
  drawMetricRow(29, "D-WRITE:", diskW_Speed);

  // Network receive throughput.
  drawMetricRow(40, "NET-DL :", netDown_Speed);

  // Network transmit throughput.
  drawMetricRow(51, "NET-UL :", netUp_Speed);

  // Update the physical OLED display.
  display.display();
}


// ------------------------------------------------------------
// DASHBOARD PAGE DISPATCHER
// ------------------------------------------------------------

// Selects the appropriate rendering function according
// to the currently active dashboard page.
//
// Page 0: System status.
// Page 1: Disk and network I/O.
void updateDisplay() {
  if (currentPage == 0)
    drawPageSystem();
  else
    drawPageIO();
}


// ============================================================
// LINUX STATISTICS PARSER
// ============================================================

// Parses the colon-separated monitoring payload received
// from the Linux host.
//
// Expected payload format:
//
// TEMP:RAM:CPU_TOTAL:CPU_IDLE:UPTIME:
// DISK_READ:DISK_WRITE:NET_RX:NET_TX
//
// All nine fields must be present and non-empty.
//
// The function performs:
//   1. Payload field extraction.
//   2. Input validation.
//   3. Temperature, RAM and uptime updates.
//   4. CPU utilization calculation.
//   5. Disk and network throughput calculation.
//   6. Performance baseline updates.
//   7. OLED dashboard refresh.
void parseStats(const String& payload) {

  // Storage for the nine expected data fields.
  String fields[9];

  // Current position in the payload string.
  int start = 0;

  // Extract the first eight fields using ':' as delimiter.
  for (int i = 0; i < 8; i++) {

    // Find the next field separator.
    int separator = payload.indexOf(':', start);

    // Reject malformed payloads with missing separators.
    if (separator < 0) return;

    // Extract the current field.
    fields[i] = payload.substring(start, separator);

    // Move to the beginning of the next field.
    start = separator + 1;
  }

  // Extract the final field.
  fields[8] = payload.substring(start);

  // Validate all fields before performing calculations.
  for (String& field : fields) {

    // Remove leading and trailing whitespace.
    field.trim();

    // Reject empty fields.
    if (field.length() == 0) return;
  }

  // ----------------------------------------------------------
  // CPU TEMPERATURE PROCESSING
  // ----------------------------------------------------------

  // Convert the temperature string into an integer.
  long rawTemp = fields[0].toInt();

  // Accept positive temperature values.
  if (rawTemp > 0)

    // Convert millidegrees Celsius to degrees Celsius
    // when the input value is greater than or equal to 1000.
    // Otherwise, treat the input as an already converted value.
    cpuTemp = String(rawTemp >= 1000 ? rawTemp / 1000 : rawTemp);
  else

    // Mark temperature as unavailable.
    cpuTemp = "--";

  // ----------------------------------------------------------
  // RAM AND UPTIME PROCESSING
  // ----------------------------------------------------------

  // RAM utilization is calculated on the Linux host.
  ramUsage = fields[1];

  // Uptime is already formatted by the Linux shell command.
  upTime   = fields[4];


  // ----------------------------------------------------------
  // PERFORMANCE COUNTER EXTRACTION
  // ----------------------------------------------------------

  // Convert cumulative CPU counters into 64-bit unsigned integers.
  // 64-bit counters prevent overflow during long-running operation.
  uint64_t curCpuTotal = strtoull(fields[2].c_str(), nullptr, 10);
  uint64_t curCpuIdle  = strtoull(fields[3].c_str(), nullptr, 10);

  // Extract cumulative disk sector counters.
  uint64_t curDiskR = strtoull(fields[5].c_str(), nullptr, 10);
  uint64_t curDiskW = strtoull(fields[6].c_str(), nullptr, 10);

  // Extract cumulative network byte counters.
  uint64_t curNetRx = strtoull(fields[7].c_str(), nullptr, 10);
  uint64_t curNetTx = strtoull(fields[8].c_str(), nullptr, 10);

  // Capture the current ESP32 uptime in milliseconds.
  unsigned long now = millis();


  // ----------------------------------------------------------
  // PERFORMANCE CALCULATIONS
  // ----------------------------------------------------------

  // Calculations require a previously stored baseline sample.
  // The first received sample only initializes the counters.
  if (havePreviousSample) {

    // --------------------------------------------------------
    // CPU UTILIZATION CALCULATION
    // --------------------------------------------------------

    // Verify that cumulative CPU counters have increased
    // or remained consistent between consecutive samples.
    if (curCpuTotal > prevCpuTotal && curCpuIdle >= prevCpuIdle) {

      // Calculate total CPU time difference.
      uint64_t deltaTotal = curCpuTotal - prevCpuTotal;

      // Calculate idle CPU time difference.
      uint64_t deltaIdle  = curCpuIdle - prevCpuIdle;

      // Validate idle time against total elapsed CPU time.
      if (deltaIdle <= deltaTotal) {

        // Calculate non-idle CPU time.
        uint64_t deltaBusy = deltaTotal - deltaIdle;

        // Calculate CPU utilization percentage.
        //
        // Formula:
        // CPU Usage = (Busy Time / Total Time) * 100
        //
        // The additional deltaTotal / 2 provides rounding
        // instead of simply truncating the fractional result.
        unsigned int percent = (unsigned int)((deltaBusy * 100ULL + deltaTotal / 2) / deltaTotal);

        // Update the CPU utilization display value.
        cpuUsage = String(percent);
      }
    }

    // --------------------------------------------------------
    // SAMPLING INTERVAL
    // --------------------------------------------------------

    // Calculate elapsed time between consecutive samples.
    // Convert milliseconds into seconds.
    double elapsedSec = (now - lastCalcTime) / 1000.0;

    // Avoid division by zero.
    if (elapsedSec > 0.0) {

      // ------------------------------------------------------
      // DISK THROUGHPUT CALCULATION
      // ------------------------------------------------------

      // Calculate disk read throughput.
      //
      // Linux disk statistics report sector counts.
      // Each sector is assumed to contain 512 bytes.
      //
      // Formula:
      // Read B/s = Sector Difference * 512 / Elapsed Time
      //
      // Counter rollback is treated as zero throughput.
      double readBps = curDiskR >= prevDiskR ? (double)(curDiskR - prevDiskR) * 512.0 / elapsedSec : 0.0;

      // Calculate disk write throughput.
      double writeBps = curDiskW >= prevDiskW ? (double)(curDiskW - prevDiskW) * 512.0 / elapsedSec : 0.0;

      // ------------------------------------------------------
      // NETWORK THROUGHPUT CALCULATION
      // ------------------------------------------------------

      // Calculate received network traffic per second.
      // Network counters are already expressed in bytes.
      double downBps = curNetRx >= prevNetRx ? (double)(curNetRx - prevNetRx) / elapsedSec : 0.0;

      // Calculate transmitted network traffic per second.
      double upBps   = curNetTx >= prevNetTx ? (double)(curNetTx - prevNetTx) / elapsedSec : 0.0;

      // Convert raw throughput values into readable strings.
      diskR_Speed   = formatSpeed(readBps);
      diskW_Speed   = formatSpeed(writeBps);
      netDown_Speed = formatSpeed(downBps);
      netUp_Speed   = formatSpeed(upBps);
    }
  }

  // ----------------------------------------------------------
  // UPDATE PERFORMANCE BASELINE
  // ----------------------------------------------------------

  // Store current CPU counters for the next measurement cycle.
  prevCpuTotal = curCpuTotal;
  prevCpuIdle  = curCpuIdle;

  // Store current disk counters.
  prevDiskR    = curDiskR;
  prevDiskW    = curDiskW;

  // Store current network counters.
  prevNetRx    = curNetRx;
  prevNetTx    = curNetTx;

  // Update the timestamp of the latest performance sample.
  lastCalcTime = now;

  // Mark the baseline as initialized.
  havePreviousSample = true;

  // Refresh the active OLED dashboard page.
  updateDisplay();
}


// ============================================================
// LINUX MONITORING COMMAND GENERATOR
// ============================================================

// Constructs and transmits a Linux shell command that collects
// the system metrics required by the ESP32 dashboard.
//
// Data sources:
//
//   CPU temperature : /sys/class/hwmon/ and /sys/class/thermal/
//   RAM utilization : /proc/meminfo
//   CPU counters    : /proc/stat
//   System uptime   : /proc/uptime
//   Disk statistics : /proc/diskstats
//   Network traffic : /proc/net/dev
//
// The response begins with "DATA:" to identify monitoring
// output and distinguish it from regular terminal messages.
//
// Individual fields are separated using ':'.
void sendStatsQuery() {

  // Initialize the command with the monitoring response marker.
  String cmd = " echo DATA:";

  // ----------------------------------------------------------
  // CPU TEMPERATURE COLLECTION
  // ----------------------------------------------------------

  // Search available hwmon and thermal zone temperature sensors.
  //
  // The command reads the first available positive temperature.
  // Values below 200 are assumed to be in degrees Celsius
  // and converted to millidegrees for a consistent output.
  //
  // If no valid sensor is found, zero is returned.
  cmd += "$(sh -c 'for f in /sys/class/hwmon/hwmon*/temp*_input /sys/class/thermal/thermal_zone*/temp; do [ -f \"$f\" ] && read -r v < \"$f\" 2>/dev/null && [ \"$v\" -gt 0 ] 2>/dev/null && { [ \"$v\" -lt 200 ] && echo \"$((v*1000))\" || echo \"$v\"; exit; }; done; echo 0'): ";

  // ----------------------------------------------------------
  // RAM UTILIZATION COLLECTION
  // ----------------------------------------------------------

  // Read total and available memory from /proc/meminfo.
  //
  // RAM utilization formula:
  // Usage (%) = (1 - MemAvailable / MemTotal) * 100
  //
  // MemAvailable provides a more realistic estimate
  // of available memory than MemFree.
  cmd += "$(awk '/MemTotal/{t=$2}/MemAvailable/{a=$2}END{if(t)print int((1-a/t)*100);else print 0}' /proc/meminfo):";

  // ----------------------------------------------------------
  // CPU COUNTER COLLECTION
  // ----------------------------------------------------------

  // Extract aggregate CPU statistics from /proc/stat.
  //
  // The total CPU time is calculated by summing fields 2-9.
  // Idle time includes both idle and I/O wait counters.
  //
  // Output format:
  // TOTAL:IDLE
  //
  // These cumulative counters are used by the ESP32
  // to calculate CPU utilization between consecutive samples.
  cmd += "$(awk '/^cpu /{t=0;for(i=2;i<=9;i++)t+=$i;printf \"%.0f:%.0f\\n\",t,$5+$6}' /proc/stat):";

  // ----------------------------------------------------------
  // SYSTEM UPTIME COLLECTION
  // ----------------------------------------------------------

  // Read uptime in seconds from /proc/uptime.
  //
  // Convert seconds into hours and minutes.
  // Example: 7320 seconds becomes 2h2m.
  cmd += "$(awk '{print int($1/3600)\"h\"int(($1%3600)/60)\"m\"}' /proc/uptime):";

  // ----------------------------------------------------------
  // DISK I/O COUNTER COLLECTION
  // ----------------------------------------------------------

  // Read cumulative disk read and write sector counters.
  //
  // /proc/diskstats field mapping:
  // Field 3  = Device name
  // Field 6  = Sectors read
  // Field 10 = Sectors written
  //
  // The target device is selected using DISK_DEV.
  // Return zero counters if the device is not found.
  cmd += "$(awk '$3==\"" + String(DISK_DEV) + "\"{r=$6;w=$10;f=1}END{if(f)printf \"%s:%s\\n\",r,w;else print \"0:0\"}' /proc/diskstats):";

  // ----------------------------------------------------------
  // NETWORK I/O COUNTER COLLECTION
  // ----------------------------------------------------------

  // Read cumulative RX and TX byte counters.
  //
  // /proc/net/dev field mapping:
  // Field 1  = Network interface name
  // Field 2  = Received bytes
  // Field 10 = Transmitted bytes
  //
  // The target interface is selected using NET_IFACE.
  // Return zero counters if the interface is not found.
  cmd += "$(awk '$1==\"" + String(NET_IFACE) + ":\"{r=$2;w=$10;f=1}END{if(f)printf \"%s:%s\\n\",r,w;else print \"0:0\"}' /proc/net/dev)";

  // Send the complete monitoring command to the Linux host.
  Serial.println(cmd);
}


// ============================================================
// LINUX SHELL INITIALIZATION
// ============================================================

// Marks the Linux shell as ready for monitoring operations.
//
// This function is called when a shell prompt is detected
// or when the shell initialization timeout expires.
//
// Actions:
//   1. Disable terminal echo.
//   2. Update the authentication state.
//   3. Initialize the monitoring request timer.
//   4. Clear the prompt detection buffer.
void markShellReady() {

  // Ignore calls unless shell initialization is pending.
  if (currentState != WAIT_SHELL) return;

  // Disable terminal echo to prevent command duplication
  // in the received UART data stream.
  Serial.println("stty -echo");

  // Mark authentication and shell initialization as complete.
  currentState = LOGGED_IN;

  // Initialize the monitoring request timestamp.
  lastQueryTime = millis();

  // Clear previously received prompt characters.
  promptTail = "";
}


// ============================================================
// UART RECEIVE AND LOGIN HANDLER
// ============================================================

// Processes one character received from the Linux serial console.
//
// Responsibilities:
//   - Detect the login prompt.
//   - Submit the Linux username.
//   - Detect the password prompt.
//   - Submit the Linux password.
//   - Detect the shell prompt.
//   - Extract monitoring responses.
//
// Characters are processed incrementally because UART data
// may arrive in multiple packets or separate transmission events.
void handleSerialChar(char c) {

  // Ignore carriage return characters.
  // Newline characters are used for line processing.
  if (c == '\r') return;

  // Append the received character to the prompt detection buffer.
  promptTail += c;

  // Keep only the latest 40 characters.
  // This prevents unnecessary memory growth.
  if (promptTail.length() > 40)
    promptTail.remove(0, promptTail.length() - 40);

  // ----------------------------------------------------------
  // LOGIN PROMPT DETECTION
  // ----------------------------------------------------------

  // Detect the Linux login prompt.
  // Avoid submitting the username while waiting for a password.
  if (currentState != WAIT_PASSWORD && promptTail.indexOf("login:") >= 0) {

    // Submit the configured Linux username.
    Serial.println(LINUX_USER);

    // Move to the password authentication state.
    currentState = WAIT_PASSWORD;

    // Reset the prompt detection buffer.
    promptTail = "";
  }

  // ----------------------------------------------------------
  // PASSWORD PROMPT DETECTION
  // ----------------------------------------------------------

  else if (currentState == WAIT_PASSWORD && promptTail.indexOf("Password:") >= 0) {

    // Submit the configured Linux password.
    Serial.println(LINUX_PASS);

    // Wait for shell initialization.
    currentState = WAIT_SHELL;

    // Record the password submission timestamp.
    passwordSentAt = millis();

    // Reset the prompt detection buffer.
    promptTail = "";
  }

  // ----------------------------------------------------------
  // SHELL PROMPT DETECTION
  // ----------------------------------------------------------

  // Detect common Linux shell prompt endings.
  //
  // "$ " generally indicates a regular user shell.
  // "# " generally indicates a privileged shell.
  else if (currentState == WAIT_SHELL && (promptTail.endsWith("$ ") || promptTail.endsWith("# "))) {

    // Complete shell initialization.
    markShellReady();
  }

  // ----------------------------------------------------------
  // MONITORING RESPONSE PROCESSING
  // ----------------------------------------------------------

  // A newline indicates the end of the current received line.
  if (c == '\n') {

    // Locate the monitoring response identifier.
    // Use the last occurrence to avoid earlier terminal output.
    int marker = rxLine.lastIndexOf("DATA:");

    // Calculate the starting position of the payload.
    int dataStart = marker + 5;

    // Validate the response marker and ensure that the payload
    // starts with a numeric character.
    if (marker >= 0 && dataStart < (int)rxLine.length() && isdigit((unsigned char)rxLine.charAt(dataStart))) {

      // Extract and parse the monitoring statistics.
      parseStats(rxLine.substring(dataStart));
    }

    // Clear the receive buffer for the next line.
    rxLine = "";
    return;
  }

  // ----------------------------------------------------------
  // RECEIVE BUFFER MANAGEMENT
  // ----------------------------------------------------------

  // Append characters while the receive buffer is below
  // its maximum permitted size.
  if (rxLine.length() < 1024)
    rxLine += c;
  else

    // Reset the buffer if an oversized line is received.
    // This prevents unbounded buffer growth.
    rxLine = "";
}


// ============================================================
// ARDUINO INITIALIZATION
// ============================================================

// Executed once when the ESP32 starts.
//
// Initialization sequence:
//   1. Initialize I2C communication.
//   2. Initialize the OLED display.
//   3. Configure display rendering.
//   4. Show the initial connection screen.
//   5. Initialize UART communication.
//   6. Trigger the Linux TTY login prompt.
void setup() {

  // Initialize I2C using the configured SDA and SCL pins.
  Wire.begin(OLED_SDA, OLED_SCL);

  // Initialize the SSD1306 OLED controller.
  //
  // SSD1306_SWITCHCAPVCC enables the internal charge pump.
  // The display uses I2C communication without a dedicated
  // hardware reset GPIO.
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR, true, false)) {

    // Halt execution if OLED initialization fails.
    // The dashboard cannot operate without the display.
    while (true) delay(1000);
  }

  // Enable the extended CP437 character set.
  display.cp437(true);

  // Configure display text rendering.
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextWrap(false);

  // Clear the display framebuffer.
  display.clearDisplay();

  // Draw the initial connection frame.
  display.drawRoundRect(0, 0, 128, 64, 2, SSD1306_WHITE);

  // Display the initial connection status.
  display.setCursor(16, 26);
  display.print("CONNECTING TTY...");

  // Update the physical OLED display.
  display.display();

  // Initialize UART communication.
  // The baud rate must match the Linux serial console.
  Serial.begin(115200);

  // Allow the serial interface to stabilize.
  delay(2000);

  // Send a newline to trigger the Linux login prompt.
  Serial.println();
}


// ============================================================
// MAIN APPLICATION LOOP
// ============================================================

// Main firmware execution loop.
//
// Handles:
//   - Automatic dashboard page switching.
//   - Incoming UART data.
//   - Linux shell initialization timeout.
//   - Periodic system monitoring requests.
//
// millis() is used instead of blocking delays for periodic
// operations, allowing the firmware to remain responsive
// while performing multiple tasks.
void loop() {

  // Capture the current elapsed time.
  unsigned long now = millis();


  // ----------------------------------------------------------
  // AUTOMATIC OLED PAGE SWITCHING
  // ----------------------------------------------------------

  // Check whether the configured page interval has elapsed.
  if (now - lastPageSwitch >= PAGE_INTERVAL) {

    // Update the last page transition timestamp.
    lastPageSwitch = now;

    // Toggle between dashboard pages 0 and 1.
    currentPage = 1 - currentPage;

    // Immediately render the newly selected page.
    updateDisplay();
  }


  // ----------------------------------------------------------
  // UART RECEIVE PROCESSING
  // ----------------------------------------------------------

  // Process all currently available UART characters.
  while (Serial.available()) {

    // Read one character and pass it to the serial handler.
    handleSerialChar((char)Serial.read());
  }


  // ----------------------------------------------------------
  // SHELL INITIALIZATION TIMEOUT
  // ----------------------------------------------------------

  // If the shell prompt has not been detected within five
  // seconds after password submission, attempt to complete
  // shell initialization using the fallback mechanism.
  if (currentState == WAIT_SHELL && now - passwordSentAt >= 5000) {
    markShellReady();
  }


  // ----------------------------------------------------------
  // PERIODIC SYSTEM MONITORING
  // ----------------------------------------------------------

  // Execute monitoring requests only after shell initialization.
  if (currentState == LOGGED_IN) {

    // Check whether the monitoring interval has elapsed.
    if (now - lastQueryTime >= QUERY_INTERVAL) {

      // Update the last request timestamp.
      lastQueryTime = now;

      // Collect a new set of Linux system statistics.
      sendStatsQuery();
    }
  }

  // ----------------------------------------------------------
  // INITIAL LOGIN PROMPT TRIGGER
  // ----------------------------------------------------------

  // While waiting for the Linux login prompt, periodically
  // transmit a newline to trigger terminal prompt output.
  else if (currentState == WAIT_LOGIN && now - lastQueryTime >= 2000) {

    // Update the login prompt trigger timestamp.
    lastQueryTime = now;

    // Request terminal prompt output.
    Serial.println();
  }
}

