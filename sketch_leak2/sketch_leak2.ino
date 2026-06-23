// ============================================================
// Sistem Deteksi Kebocoran Pipa Air - ESP32
// Kelompok 1 - Mata Kuliah IoT
// ============================================================
// Alur Logika:
//   1. Startup → kedua valve TERBUKA
//   2. Flow terdeteksi → mulai hitung 10 detik
//   3. Flow masih ada setelah 10 detik → kedua valve TERTUTUP
//   4. Sensor baca 0 selama 3 detik berturut → kedua valve TERBUKA kembali
// ============================================================
// Hardware:
//   Relay  : Active LOW | Terminal NO + COM
//   Sensor : YF-B5 @ 450 pulses/liter
//   GPIO   : Relay1=D25, Relay2=D26, Sensor1=D34, Sensor2=D35
// ============================================================

// ── Logika Valve ─────────────────────────────────────────────
// Jika setelah uji air valve berperilaku TERBALIK, swap dua baris ini:
#define VALVE_OPEN  LOW   // Relay ON  → solenoid dapat arus → valve TERBUKA
#define VALVE_CLOSE HIGH  // Relay OFF → solenoid mati       → valve TERTUTUP

// ── Pin Definitions ──────────────────────────────────────────
const int RELAY1_PIN  = 25;
const int RELAY2_PIN  = 26;
const int SENSOR1_PIN = 34;  // Input-only, wajib pull-up 10kΩ eksternal ke 3.3V
const int SENSOR2_PIN = 35;  // Input-only, wajib pull-up 10kΩ eksternal ke 3.3V

// ── Konfigurasi ──────────────────────────────────────────────
const float  PULSES_PER_LITER    = 450.0;  // Tetap sama (spesifikasi YF-B5)
const float  LEAK_THRESHOLD      = 0.01;   // ← Turunkan drastis: deteksi flow sekecil mungkin
const unsigned long CALC_INTERVAL      = 5000; // ← Naikkan ke 5 detik: beri waktu lebih lama kumpulkan pulsa
const unsigned long LEAK_CONFIRM_TIME  = 5000; // Tetap 5 detik
const unsigned long CLEAR_CONFIRM_TIME = 3000; // Tetap 3 detik

// ── State Machine ─────────────────────────────────────────────
// IDLE       : Tidak ada flow, valve terbuka, sistem standby
// LEAK_WAIT  : Flow terdeteksi, menghitung mundur 10 detik
// CLOSED     : Valve tertutup, menunggu flow = 0
// CLEAR_WAIT : Flow sudah 0, menghitung mundur 3 detik sebelum buka valve
enum SystemState {
  IDLE,
  LEAK_WAIT,
  CLOSED,
  CLEAR_WAIT
};

SystemState currentState = IDLE;

// ── Timing ───────────────────────────────────────────────────
unsigned long lastCalcTime   = 0;
unsigned long leakStartTime  = 0;  // Kapan flow pertama kali terdeteksi
unsigned long clearStartTime = 0;  // Kapan flow pertama kali = 0 setelah valve tutup

// ── Pulse Counters ───────────────────────────────────────────
volatile unsigned long pulseCount1 = 0;
volatile unsigned long pulseCount2 = 0;

// ── ISR ──────────────────────────────────────────────────────
void IRAM_ATTR onSensor1Pulse() { pulseCount1++; }
void IRAM_ATTR onSensor2Pulse() { pulseCount2++; }

// ── Helper: Set kedua valve sekaligus ────────────────────────
void setBothValves(bool open) {
  digitalWrite(RELAY1_PIN, open ? VALVE_OPEN : VALVE_CLOSE);
  digitalWrite(RELAY2_PIN, open ? VALVE_OPEN : VALVE_CLOSE);
  if (open) {
    Serial.println("  [VALVE 1 & 2] >> TERBUKA");
  } else {
    Serial.println("  [VALVE 1 & 2] >> TERTUTUP");
  }
}

// ── Helper: Nama state untuk logging ─────────────────────────
const char* stateName(SystemState s) {
  switch (s) {
    case IDLE:       return "IDLE";
    case LEAK_WAIT:  return "LEAK_WAIT";
    case CLOSED:     return "CLOSED";
    case CLEAR_WAIT: return "CLEAR_WAIT";
    default:         return "UNKNOWN";
  }
}

// ── Setup ─────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println("\n╔══════════════════════════════════════╗");
  Serial.println("║  Sistem Deteksi Kebocoran Pipa Air   ║");
  Serial.println("║  Kelompok 1 - IoT                    ║");
  Serial.println("╚══════════════════════════════════════╝");
  Serial.printf("\n  Threshold bocor : %.1f L/min\n", LEAK_THRESHOLD);
  Serial.printf("  Delay tutup     : %lu detik\n", LEAK_CONFIRM_TIME / 1000);
  Serial.printf("  Delay buka      : %lu detik\n", CLEAR_CONFIRM_TIME / 1000);
  Serial.println("────────────────────────────────────────");

  // Setup relay
  pinMode(RELAY1_PIN, OUTPUT);
  pinMode(RELAY2_PIN, OUTPUT);

  // Default: kedua valve TERBUKA saat startup
  Serial.println("\n[INIT] Membuka kedua valve...");
  setBothValves(true);

  // Setup sensor (pull-up eksternal 10kΩ wajib dipasang)
  pinMode(SENSOR1_PIN, INPUT);
  pinMode(SENSOR2_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(SENSOR1_PIN), onSensor1Pulse, RISING);
  attachInterrupt(digitalPinToInterrupt(SENSOR2_PIN), onSensor2Pulse, RISING);

  lastCalcTime = millis();
  currentState = IDLE;

  Serial.println("[INIT] Sistem aktif. Memantau aliran...\n");
}

// ── Loop Utama ────────────────────────────────────────────────
void loop() {
  unsigned long now = millis();

  // ── Baca & hitung flow setiap 1 detik ──────────────────────
  if (now - lastCalcTime >= CALC_INTERVAL) {
    lastCalcTime = now;

    // Ambil pulse count secara atomic
    noInterrupts();
    unsigned long count1 = pulseCount1;
    unsigned long count2 = pulseCount2;
    pulseCount1 = 0;
    pulseCount2 = 0;
    interrupts();

    // Konversi ke L/min
    float flow1 = (count1 * 60.0) / PULSES_PER_LITER;
    float flow2 = (count2 * 60.0) / PULSES_PER_LITER;
    bool  anyFlow = (flow1 > LEAK_THRESHOLD || flow2 > LEAK_THRESHOLD);

    // Log pembacaan sensor
    Serial.printf("[%s] Sensor1: %.3f L/min | Sensor2: %.3f L/min",
      stateName(currentState), flow1, flow2);

    // ── State Machine ─────────────────────────────────────────
    switch (currentState) {

      // ── IDLE: Valve terbuka, menunggu flow ─────────────────
      case IDLE:
        if (anyFlow) {
          leakStartTime = now;
          currentState  = LEAK_WAIT;
          Serial.printf("\n  ⚠ Flow terdeteksi! Menghitung %lu detik...\n",
            LEAK_CONFIRM_TIME / 1000);
        } else {
          Serial.println(" | Aman.");
        }
        break;

      // ── LEAK_WAIT: Flow ada, hitung mundur 10 detik ────────
      case LEAK_WAIT:
        if (!anyFlow) {
          // Flow berhenti sebelum 10 detik → kembali IDLE
          currentState = IDLE;
          Serial.println("\n  [OK] Flow berhenti, kembali standby.");

        } else {
          unsigned long elapsed = (now - leakStartTime) / 1000;
          Serial.printf(" | Tutup dalam %lu detik...\n",
            (LEAK_CONFIRM_TIME / 1000) - elapsed);

          if (now - leakStartTime >= LEAK_CONFIRM_TIME) {
            // 10 detik terpenuhi → tutup semua valve
            Serial.println("\n  🚨 KEBOCORAN DIKONFIRMASI! Menutup semua valve...");
            setBothValves(false);
            currentState = CLOSED;
          }
        }
        break;

      // ── CLOSED: Valve tertutup, tunggu flow = 0 ────────────
      case CLOSED:
        if (!anyFlow) {
          clearStartTime = now;
          currentState   = CLEAR_WAIT;
          Serial.printf("\n  Flow = 0. Menghitung %lu detik sebelum buka valve...\n",
            CLEAR_CONFIRM_TIME / 1000);
        } else {
          Serial.printf(" | Masih ada flow, valve tetap tertutup.\n");
        }
        break;

      // ── CLEAR_WAIT: Flow = 0, hitung mundur 3 detik ────────
      case CLEAR_WAIT:
        if (anyFlow) {
          // Flow muncul lagi sebelum 3 detik → kembali CLOSED
          currentState = CLOSED;
          Serial.println("\n  ⚠ Flow terdeteksi lagi, valve tetap tertutup.");

        } else {
          unsigned long elapsed = (now - clearStartTime) / 1000;
          Serial.printf(" | Buka dalam %lu detik...\n",
            (CLEAR_CONFIRM_TIME / 1000) - elapsed);

          if (now - clearStartTime >= CLEAR_CONFIRM_TIME) {
            // 3 detik terpenuhi → buka semua valve
            Serial.println("\n  ✓ Jalur aman. Membuka kembali semua valve...");
            setBothValves(true);
            currentState = IDLE;
          }
        }
        break;
    }
  }
}