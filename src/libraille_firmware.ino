#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_PWMServoDriver.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>

// ================= PINAGEM E HARDWARE =================
const int PINO_SDA = 8;
const int PINO_SCL = 9;

const int BTN_ANTERIOR = 2; // GPIO 2: Retroceder
const int BTN_PAUSE    = 3; // GPIO 3: Play/Pause / Bookmark / Apagar (10s)
const int BTN_AVANCAR  = 4; // GPIO 4: Avançar

const int CANAL_SERVO[6] = {0, 1, 2, 3, 4, 6};

// Valores padrão de fábrica (usados como fallback ou ao restaurar padrão)
const int PADRAO_REPOUSO[6]  = {283, 318, 208, 322, 422, 356};
const int PADRAO_ELEVACAO[6] = {398, 445, 274, 255, 305, 248};

// Valores ativos em RAM (carregados da Flash no boot e editáveis pelo painel web)
int PULSO_REPOUSO[6]  = {283, 318, 208, 322, 422, 356};
int PULSO_ELEVACAO[6] = {398, 445, 274, 255, 305, 248};

const int PASSOS_SUAVES = 15;
const int ATRASO_PASSO  = 16;

// ================= CONFIGURAÇÕES DE SEGURANÇA E LIMITES =================
const char* WIFI_DEV_SSID  = "LiBraille-Dev";
const char* WIFI_DEV_SENHA = "12345678";   // Mínimo 8 caracteres

// Define se a gravação de firmware via Wi-Fi (OTA) está habilitada
constexpr bool OTA_HABILITADO = true;

// Define se o autoteste individual dos pinos ocorre na inicialização
constexpr bool AUTOTESTE_NO_BOOT = true;

constexpr size_t TAMANHO_MAXIMO_LIVRO = 65536;
constexpr size_t TEXTO_LIVRE_MAX_CARACTERES = 2000;

// ================= ARMAZENAMENTO E ESTADO =================
const char* ARQUIVO_LIVRO = "/libraille_livro.bin";
const char* ARQUIVO_TEMPORARIO = "/libraille_livro.tmp";
Adafruit_PWMServoDriver pca = Adafruit_PWMServoDriver(0x40);
Preferences prefs;
WebServer server(80);

bool pcaOk = false;
bool modoAutomatico = false;
bool modoBolso = false;
bool temLivroUsuario = false;
bool vitrineHabilitada = true;

// Modos de operação: 0 = Livro/Texto Livre | 1 = Alfabeto A-Z | 2 = Números 0-9
int modoDev = 0;

// Animações contínuas: 0 = Nenhuma | 1 = Ondinhas | 2 = Batimento | 3 = Chuva Aleatória | 4 = Modo Vitrine
int animacaoContinua = 0;
unsigned long ultimoPassoAnim = 0;
int passoAnim = 0;

// Tempos do Modo Vitrine
const unsigned long TEMPO_INATIVIDADE_VITRINE_MS = 180000UL; // 3 minutos de inatividade para ativar
const unsigned long INTERVALO_CICLO_VITRINE_MS   = 240000UL; // 4 minutos de pausa entre ciclos
unsigned long ultimaAtividadeUsuario = 0;

uint8_t* bufferLivro = nullptr;
size_t tamanhoLivro = 0;
size_t indiceAtual = 0;
uint8_t mascaraAtual = 0x00;
String labelAtual = "Iniciando...";
String subLabelAtual = "";

unsigned long intervaloAutoMs = 1500;
unsigned long ultimoAvancoAuto = 0;

const uint8_t ALFABETO_DEV[26] = {
  0b000001, 0b000011, 0b001001, 0b011001, 0b010001, 0b001011, 0b011011, 0b010011,
  0b001010, 0b011010, 0b000101, 0b000111, 0b001101, 0b011101, 0b010101, 0b001111,
  0b011111, 0b010111, 0b001110, 0b011110, 0b100101, 0b100111, 0b111010, 0b101101,
  0b111101, 0b110101
};

const uint8_t NUMEROS_DEV[11] = {
  0b111100, // Sinal de número # (pontos 3, 4, 5, 6)
  0b011010, 0b000001, 0b000011, 0b001001, 0b011001,
  0b010001, 0b001011, 0b011011, 0b010011, 0b001010
};

const char* LABELS_NUMEROS[11] = {
  "Sinal de Número (#)", "Número 0", "Número 1", "Número 2", "Número 3",
  "Número 4", "Número 5", "Número 6", "Número 7", "Número 8", "Número 9"
};

int pulsoAtual[6];

void mostrarCelulaAtual();

// ================= VALIDAÇÃO DE INTEGRIDADE (CRC32) =================
// Calcula o checksum CRC32 (padrão zlib/Ethernet) para validar o arquivo binário recebido
uint32_t atualizarCrc32(uint32_t crcAnterior, const uint8_t* dados, size_t tamanho) {
  uint32_t crc = ~crcAnterior;
  for (size_t i = 0; i < tamanho; i++) {
    crc ^= dados[i];
    for (int bit = 0; bit < 8; bit++) {
      crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320UL : (crc >> 1);
    }
  }
  return ~crc;
}

// ================= CALIBRAGEM NA MEMÓRIA FLASH =================
void carregarCalibragemDaFlash() {
  for (int i = 0; i < 6; i++) {
    String kRep = "rep" + String(i);
    String kEle = "ele" + String(i);
    PULSO_REPOUSO[i]  = constrain(prefs.getInt(kRep.c_str(), PADRAO_REPOUSO[i]), 150, 550);
    PULSO_ELEVACAO[i] = constrain(prefs.getInt(kEle.c_str(), PADRAO_ELEVACAO[i]), 150, 550);
  }
}

void salvarCalibragemNaFlash() {
  for (int i = 0; i < 6; i++) {
    String kRep = "rep" + String(i);
    String kEle = "ele" + String(i);
    prefs.putInt(kRep.c_str(), PULSO_REPOUSO[i]);
    prefs.putInt(kEle.c_str(), PULSO_ELEVACAO[i]);
  }
}

void restaurarCalibragemPadrao() {
  for (int i = 0; i < 6; i++) {
    PULSO_REPOUSO[i]  = PADRAO_REPOUSO[i];
    PULSO_ELEVACAO[i] = PADRAO_ELEVACAO[i];
    String kRep = "rep" + String(i);
    String kEle = "ele" + String(i);
    prefs.remove(kRep.c_str());
    prefs.remove(kEle.c_str());
  }
}

// ================= DECODIFICADOR DE CELA PARA TEXTO =================
// Converte a máscara binária de 6 pontos em descrição textual para exibição no painel web
String decodificarCelaParaLeigo(uint8_t masc, bool aposMaiuscula, bool emModoNumero) {
  if (masc == 0x00)     return "Espaço em branco";
  if (masc == 0b101000) return "Sinal de Maiúscula";
  if (masc == 0b111100) return "Sinal de Número (#)";

  if (emModoNumero) {
    for (int d = 0; d < 10; d++) {
      if (masc == NUMEROS_DEV[d + 1]) {
        return "Número " + String(d);
      }
    }
  }

  for (int i = 0; i < 26; i++) {
    if (masc == ALFABETO_DEV[i]) {
      char letra = (aposMaiuscula ? 'A' : 'a') + i;
      return String(aposMaiuscula ? "Letra Maiúscula: " : "Letra: ") + letra;
    }
  }

  switch (masc) {
    case 0b110111: return aposMaiuscula ? "Letra: Á" : "Letra: á";
    case 0b111111: return aposMaiuscula ? "Letra: É" : "Letra: é";
    case 0b001100: return aposMaiuscula ? "Letra: Í" : "Letra: í";
    case 0b101100: return aposMaiuscula ? "Letra: Ó" : "Letra: ó";
    case 0b111110: return aposMaiuscula ? "Letra: Ú" : "Letra: ú";
    case 0b100001: return aposMaiuscula ? "Letra: Â" : "Letra: â";
    case 0b100011: return aposMaiuscula ? "Letra: Ê" : "Letra: ê / Parêntese (()";
    case 0b111001: return aposMaiuscula ? "Letra: Ô" : "Letra: ô"; // Pontos 1, 4, 5, 6
    case 0b011100: return aposMaiuscula ? "Letra: Ã" : "Letra: ã / Parêntese ())";
    case 0b101010: return aposMaiuscula ? "Letra: Õ" : "Letra: õ";
    case 0b101111: return aposMaiuscula ? "Letra: Ç" : "Letra: ç";
    case 0b101011: return aposMaiuscula ? "Letra: À" : "Letra: à"; // Pontos 1, 2, 4, 6

    case 0b000010: return "Pontuação: Vírgula (,)";
    case 0b000110: return "Pontuação: Ponto e vírgula (;)";
    case 0b010010: return "Pontuação: Dois-pontos (:)";
    case 0b000100: return "Pontuação: Ponto final (.)";
    case 0b100010: return "Pontuação: Interrogação (?)";
    case 0b010110: return "Pontuação: Exclamação (!)";
    case 0b100100: return "Pontuação: Hífen (-)";
    case 0b100110: return "Pontuação: Aspas (\")";
  }

  char hexBuf[12];
  snprintf(hexBuf, sizeof(hexBuf), "0x%02X", masc);
  return "Símbolo Especial (" + String(hexBuf) + ")";
}

String listarPontosAtivos(uint8_t masc) {
  if (masc == 0x00) return "Todos os pinos abaixados";
  String s = "Pontos elevados: ";
  bool primeiro = true;
  for (int i = 0; i < 6; i++) {
    if ((masc >> i) & 0x01) {
      if (!primeiro) s += ", ";
      s += String(i + 1);
      primeiro = false;
    }
  }
  return s;
}

// ================= IDENTIFICADOR ÚNICO DO HARDWARE =================
String obterDeviceID() {
  uint64_t chipid = ESP.getEfuseMac();
  char idStr[24];
  snprintf(idStr, sizeof(idStr), "LB-%04X%08X", (uint16_t)(chipid >> 32), (uint32_t)chipid);
  return String(idStr);
}

// ================= CONTROLE DOS SERVOS E FEEDBACKS TÁTEIS =================
// Interpola suavemente a posição atual dos 6 servos até os pulsos alvo
void moverSuavePara(const int alvos[6], int passos = PASSOS_SUAVES, int atraso = ATRASO_PASSO) {
  if (!pcaOk) return;
  int inicio[6];
  for (int i = 0; i < 6; i++) inicio[i] = pulsoAtual[i];

  for (int p = 1; p <= passos; p++) {
    for (int i = 0; i < 6; i++) {
      int val = inicio[i] + ((alvos[i] - inicio[i]) * p) / passos;
      pca.setPWM(CANAL_SERVO[i], 0, val);
      pulsoAtual[i] = val;
    }
    delay(atraso);
  }
}

// Energiza cada servo sequencialmente para evitar pico de corrente no boot
void inicializarServosEscalonado() {
  if (!pcaOk) return;
  for (int i = 0; i < 6; i++) {
    pca.setPWM(CANAL_SERVO[i], 0, PULSO_REPOUSO[i]);
    pulsoAtual[i] = PULSO_REPOUSO[i];
    delay(120);
  }
  delay(300);
}

void autotestePinoAPino() {
  if (!pcaOk) return;
  for (int i = 0; i < 6; i++) {
    int alvos[6];
    for (int k = 0; k < 6; k++) alvos[k] = PULSO_REPOUSO[k];
    alvos[i] = PULSO_ELEVACAO[i];
    moverSuavePara(alvos, 10, 12);
    delay(150);
    moverSuavePara(PULSO_REPOUSO, 10, 12);
    delay(80);
  }
}

void moverServoIndividualCalibragem(int idx, int pulsoAlvo, bool elevado) {
  if (idx < 0 || idx > 5) return;
  pulsoAlvo = constrain(pulsoAlvo, 150, 550);
  int alvos[6];
  for (int i = 0; i < 6; i++) alvos[i] = PULSO_REPOUSO[i];
  alvos[idx] = pulsoAlvo;

  modoAutomatico = false;
  modoBolso = false;
  animacaoContinua = 0;
  mascaraAtual = elevado ? (1 << idx) : 0x00;
  labelAtual = "Calibrando Pino " + String(idx + 1) + (elevado ? " (Elevação)" : " (Repouso)");
  subLabelAtual = "Pulso PWM atual: " + String(pulsoAlvo);

  moverSuavePara(alvos, 10, 12);
}

void repousarTodos(bool cortarPWM) {
  mascaraAtual = 0x00;
  moverSuavePara(PULSO_REPOUSO);
  delay(80);
  if (cortarPWM && pcaOk) {
    for (int i = 0; i < 6; i++) pca.setPWM(CANAL_SERVO[i], 0, 0);
  }
}

void aplicarMascaraDireta(uint8_t mascara, String lbl, String sub = "") {
  modoBolso = false;
  mascaraAtual = mascara;
  labelAtual = lbl;
  subLabelAtual = sub.length() > 0 ? sub : listarPontosAtivos(mascara);
  int alvos[6];
  for (int i = 0; i < 6; i++) {
    alvos[i] = ((mascara >> i) & 0x01) ? PULSO_ELEVACAO[i] : PULSO_REPOUSO[i];
  }
  moverSuavePara(alvos, 8, 12);
}

void exibirMascaraBraille(uint8_t mascara, String lbl = "", String sub = "") {
  modoBolso = false;
  // Passa pelo repouso apenas quando duas celas consecutivas possuem a mesma máscara
  const bool celulaIgualAAnterior = (mascara == mascaraAtual);
  mascaraAtual = mascara;
  if (lbl.length() > 0) labelAtual = lbl;
  subLabelAtual = sub.length() > 0 ? sub : listarPontosAtivos(mascara);

  int alvos[6];
  for (int i = 0; i < 6; i++) {
    bool ativo = (mascara >> i) & 0x01;
    alvos[i] = ativo ? PULSO_ELEVACAO[i] : PULSO_REPOUSO[i];
  }
  if (celulaIgualAAnterior) {
    moverSuavePara(PULSO_REPOUSO);
    delay(90);
  }
  moverSuavePara(alvos);
}

void feedbackTrocaModo() {
  int alvos[6];
  for (int i = 0; i < 6; i++) alvos[i] = PULSO_REPOUSO[i];
  alvos[0] = PULSO_ELEVACAO[0];
  moverSuavePara(alvos);
  delay(150);
  moverSuavePara(PULSO_REPOUSO);
}

void feedbackFimTexto() {
  labelAtual = "Fim do texto";
  subLabelAtual = "Dois pulsos nos pontos 1 e 4";
  int alvos[6];
  for (int i = 0; i < 6; i++) alvos[i] = PULSO_REPOUSO[i];
  alvos[0] = PULSO_ELEVACAO[0];
  alvos[3] = PULSO_ELEVACAO[3];
  for (int r = 0; r < 2; r++) {
    moverSuavePara(alvos);
    delay(150);
    moverSuavePara(PULSO_REPOUSO);
    delay(130);
  }
}

void feedbackArquivoApagado() {
  labelAtual = "Nenhum livro salvo";
  subLabelAtual = vitrineHabilitada ? "Entrando no Modo Vitrine..." : "Memória restaurada para o padrão";
  for (int r = 0; r < 3; r++) {
    moverSuavePara(PULSO_ELEVACAO, 8, 10);
    delay(140);
    moverSuavePara(PULSO_REPOUSO, 8, 10);
    delay(120);
  }
}

void feedbackTransferenciaConcluida() {
  const uint8_t linhas[3] = {0b100100, 0b010010, 0b001001};
  for (int ciclo = 0; ciclo < 2; ciclo++) {
    for (int l = 0; l < 3; l++) {
      exibirMascaraBraille(linhas[l], "Novo livro recebido!", "Onda de confirmação");
      delay(90);
    }
  }
  repousarTodos(false);
  delay(250);
}

void feedbackBookmarkSalvo() {
  int alvos[6];
  for (int i = 0; i < 6; i++) alvos[i] = PULSO_REPOUSO[i];
  alvos[2] = PULSO_ELEVACAO[2];
  alvos[5] = PULSO_ELEVACAO[5];
  mascaraAtual = 0b100100;
  labelAtual = "Marcador salvo!";
  subLabelAtual = "Posição gravada na memória";
  moverSuavePara(alvos);
  delay(3000);
  moverSuavePara(PULSO_REPOUSO);
}

void feedbackBarraProgresso() {
  size_t total = (modoDev == 1) ? 26 : ((modoDev == 2) ? 11 : tamanhoLivro);
  if (total == 0) return;
  int pct = (indiceAtual + 1) * 100 / total;
  int nivel = constrain(map(indiceAtual + 1, 1, total, 1, 6), 1, 6);
  int alvos[6];
  uint8_t m = 0;
  for (int i = 0; i < 6; i++) {
    bool up = (i < nivel);
    alvos[i] = up ? PULSO_ELEVACAO[i] : PULSO_REPOUSO[i];
    if (up) m |= (1 << i);
  }
  mascaraAtual = m;
  labelAtual = "Progresso: " + String(pct) + "%";
  subLabelAtual = String(nivel) + " de 6 pinos levantados";
  moverSuavePara(alvos);
  delay(1500);
}

void rodarDadoTatil() {
  animacaoContinua = 0;
  modoAutomatico = false;
  for (int i = 0; i < 10; i++) {
    int r = random(1, 7);
    uint8_t m = (1 << r) - 1;
    aplicarMascaraDireta(m, "Sorteando dado...", "Rolando pinos...");
    delay(70 + i * 18);
  }
  int resultado = random(1, 7);
  uint8_t mascFinal = (1 << resultado) - 1;
  exibirMascaraBraille(mascFinal, "Dado Tátil: Número " + String(resultado), String(resultado) + " pino(s) levantado(s)");
}

void ativarModoVitrine() {
  if (!vitrineHabilitada) return;
  modoAutomatico = false;
  modoBolso = false;
  animacaoContinua = 4;
  passoAnim = 0;
  ultimoPassoAnim = 0;
}

// ================= CONVERSOR DE TEXTO LIVRE PARA BINÁRIO =================
// Converte texto ASCII simples em celas Braille na RAM e retorna false em caso de falha
bool carregarTextoLivre(const String& txt) {
  if (txt.length() == 0 || txt.length() > TEXTO_LIVRE_MAX_CARACTERES) return false;

  uint8_t* temp = (uint8_t*)malloc(txt.length() * 3 + 4);
  if (temp == nullptr) return false;

  size_t count = 0;
  bool emNumero = false;

  for (size_t i = 0; i < txt.length(); i++) {
    char c = txt[i];

    if (c >= 'A' && c <= 'Z') {
      emNumero = false;
      temp[count++] = 0b101000;
      temp[count++] = ALFABETO_DEV[c - 'A'];
    } else if (c >= 'a' && c <= 'z') {
      emNumero = false;
      temp[count++] = ALFABETO_DEV[c - 'a'];
    } else if (c >= '0' && c <= '9') {
      if (!emNumero) {
        temp[count++] = 0b111100;
        emNumero = true;
      }
      temp[count++] = NUMEROS_DEV[(c - '0') + 1];
    } else if (c == ' ') {
      emNumero = false;
      temp[count++] = 0x00;
    } else if (c == ',') {
      emNumero = false;
      temp[count++] = 0b000010;
    } else if (c == ';') {
      emNumero = false;
      temp[count++] = 0b000110;
    } else if (c == ':') {
      emNumero = false;
      temp[count++] = 0b010010;
    } else if (c == '.') {
      emNumero = false;
      temp[count++] = 0b000100;
    } else if (c == '?') {
      emNumero = false;
      temp[count++] = 0b100010;
    } else if (c == '!') {
      emNumero = false;
      temp[count++] = 0b010110;
    } else if (c == '-') {
      emNumero = false;
      temp[count++] = 0b100100;
    }
  }

  if (count == 0) temp[count++] = 0x00;

  if (bufferLivro != nullptr) free(bufferLivro);
  bufferLivro = temp;
  tamanhoLivro = count;
  indiceAtual = 0;
  modoDev = 0;
  temLivroUsuario = true;
  return true;
}

// ================= MEMÓRIA FLASH E NAVEGAÇÃO DE LEITURA =================
void carregarLivroDaFlash() {
  if (bufferLivro != nullptr) {
    free(bufferLivro);
    bufferLivro = nullptr;
  }
  tamanhoLivro = 0;
  temLivroUsuario = false;

  if (LittleFS.exists(ARQUIVO_LIVRO)) {
    File file = LittleFS.open(ARQUIVO_LIVRO, "r");
    if (file) {
      tamanhoLivro = file.size();
      if (tamanhoLivro > 0) {
        bufferLivro = (uint8_t*)malloc(tamanhoLivro);
        if (bufferLivro != nullptr) {
          file.read(bufferLivro, tamanhoLivro);
          temLivroUsuario = true;
        }
      }
      file.close();
    }
  }

  if (!temLivroUsuario) {
    const uint8_t demo[] = {
      0b101000, 0b000111, // L maiúsculo
      0b001010,           // i
      0b101000, 0b000011, // B maiúsculo
      0b010111, 0b000001, 0b001010, 0b000111, 0b000111, 0b010001 // raille
    };
    tamanhoLivro = sizeof(demo);
    bufferLivro = (uint8_t*)malloc(tamanhoLivro);
    if (bufferLivro != nullptr) {
      memcpy(bufferLivro, demo, tamanhoLivro);
    }
    indiceAtual = 0;
    if (vitrineHabilitada) {
      ativarModoVitrine();
    }
    return;
  }

  indiceAtual = prefs.getUInt("pos", 0);
  if (indiceAtual >= tamanhoLivro) indiceAtual = 0;
}

void apagarLivroSalvo() {
  animacaoContinua = 0;
  modoAutomatico = false;
  modoDev = 0;
  if (LittleFS.exists(ARQUIVO_LIVRO)) {
    LittleFS.remove(ARQUIVO_LIVRO);
  }
  prefs.putUInt("pos", 0);
  feedbackArquivoApagado();
  carregarLivroDaFlash();
  if (animacaoContinua == 0) {
    mostrarCelulaAtual();
  }
}

void mostrarCelulaAtual() {
  if (modoDev == 1) {
    size_t i = indiceAtual % 26;
    char ch = 'A' + i;
    exibirMascaraBraille(ALFABETO_DEV[i], String("Letra: ") + ch, listarPontosAtivos(ALFABETO_DEV[i]));
    return;
  }
  if (modoDev == 2) {
    size_t i = indiceAtual % 11;
    exibirMascaraBraille(NUMEROS_DEV[i], LABELS_NUMEROS[i], listarPontosAtivos(NUMEROS_DEV[i]));
    return;
  }
  if (bufferLivro != nullptr && tamanhoLivro > 0) {
    if (indiceAtual >= tamanhoLivro) indiceAtual = 0;
    uint8_t atual = bufferLivro[indiceAtual];

    bool aposMaiuscula = (indiceAtual > 0 && bufferLivro[indiceAtual - 1] == 0b101000);
    if (!aposMaiuscula && atual != 0x00 && atual != 0b101000) {
      for (int k = (int)indiceAtual - 1; k >= 1; k--) {
        if (bufferLivro[k] == 0x00) break;
        if (bufferLivro[k] == 0b101000 && bufferLivro[k - 1] == 0b101000) {
          aposMaiuscula = true;
          break;
        }
      }
    }

    bool emModoNumero = false;
    for (int k = (int)indiceAtual - 1; k >= 0; k--) {
      uint8_t prev = bufferLivro[k];
      if (prev == 0b111100) { emModoNumero = true; break; }
      if (prev == 0x00 || prev == 0b101000) break;
      bool ehDigitoOuSeparador = (prev == 0b000100 || prev == 0b000010);
      for (int d = 1; d <= 10; d++) {
        if (prev == NUMEROS_DEV[d]) { ehDigitoOuSeparador = true; break; }
      }
      if (!ehDigitoOuSeparador) break;
    }

    String significado = decodificarCelaParaLeigo(atual, aposMaiuscula, emModoNumero);
    String origem = temLivroUsuario ? "Cela " : "Demo • Cela ";
    String detalhe = listarPontosAtivos(atual) + " • " + origem + String(indiceAtual + 1) + " de " + String(tamanhoLivro);
    exibirMascaraBraille(atual, significado, detalhe);
  }
}

void avancarCelula() {
  size_t limite = (modoDev == 1) ? 26 : ((modoDev == 2) ? 11 : tamanhoLivro);
  if (limite == 0) return;

  if (indiceAtual + 1 < limite) {
    indiceAtual++;
    mostrarCelulaAtual();
  } else {
    modoAutomatico = false;
    feedbackFimTexto();
    mostrarCelulaAtual();
  }
}

void retrocederCelula() {
  if (indiceAtual > 0) {
    indiceAtual--;
    mostrarCelulaAtual();
  } else {
    feedbackTrocaModo();
    mostrarCelulaAtual();
  }
}

void pularProximaPalavra() {
  if (modoDev != 0 || bufferLivro == nullptr) return;
  size_t i = indiceAtual;
  while (i < tamanhoLivro && bufferLivro[i] != 0x00) i++;
  while (i < tamanhoLivro && bufferLivro[i] == 0x00) i++;
  if (i < tamanhoLivro) {
    indiceAtual = i;
    mostrarCelulaAtual();
  } else {
    feedbackFimTexto();
  }
}

void voltarInicioPalavra() {
  if (modoDev != 0 || bufferLivro == nullptr || indiceAtual == 0) return;
  size_t i = indiceAtual;
  if (bufferLivro[i] == 0x00 && i > 0) i--;
  while (i > 0 && bufferLivro[i - 1] != 0x00) i--;
  indiceAtual = i;
  mostrarCelulaAtual();
}

// ================= ANIMAÇÕES CONTÍNUAS E MODO VITRINE =================
void processarAnimacaoContinua() {
  if (animacaoContinua == 0 || modoBolso) return;

  if (animacaoContinua == 1) {
    if (millis() - ultimoPassoAnim >= 180) {
      ultimoPassoAnim = millis();
      const int seq[10] = {0, 1, 2, 3, 4, 5, 4, 3, 2, 1};
      int pino = seq[passoAnim % 10];
      aplicarMascaraDireta(1 << pino, "Animação: Ondinha Contínua", "Pino " + String(pino + 1) + " ativo");
      passoAnim++;
    }
  } else if (animacaoContinua == 2) {
    const uint8_t batidas[4] = {0b010010, 0x00, 0b010010, 0x00};
    const unsigned long tempos[4] = {160, 140, 160, 750};
    int fase = passoAnim % 4;
    if (millis() - ultimoPassoAnim >= tempos[fase]) {
      ultimoPassoAnim = millis();
      passoAnim++;
      int prox = passoAnim % 4;
      aplicarMascaraDireta(batidas[prox], "Animação: Batimento Cardíaco", "Pulsação tátil contínua");
    }
  } else if (animacaoContinua == 3) {
    if (millis() - ultimoPassoAnim >= 240) {
      ultimoPassoAnim = millis();
      uint8_t masc = random(1, 64);
      aplicarMascaraDireta(masc, "Animação: Chuva Aleatória", listarPontosAtivos(masc));
    }
  } else if (animacaoContinua == 4) {
    if (!vitrineHabilitada) {
      animacaoContinua = 0;
      mostrarCelulaAtual();
      return;
    }

    unsigned long espera = 0;
    if (passoAnim == 0) {
      espera = 0;
    } else if (passoAnim == 15) {
      espera = INTERVALO_CICLO_VITRINE_MS;
    } else if (passoAnim >= 9) {
      espera = 160;
    } else {
      espera = 650;
    }

    if (millis() - ultimoPassoAnim < espera) return;
    ultimoPassoAnim = millis();

    const uint8_t letrasVitrine[9] = {
      0b000111, // L
      0b001010, // i
      0b000011, // B
      0b010111, // r
      0b000001, // a
      0b001010, // i
      0b000111, // l
      0b000111, // l
      0b010001  // e
    };
    const char charsVitrine[9] = {'L', 'i', 'B', 'r', 'a', 'i', 'l', 'l', 'e'};

    if (passoAnim < 9) {
      String titulo = String("Vitrine • LiBraille (") + charsVitrine[passoAnim] + ")";
      exibirMascaraBraille(letrasVitrine[passoAnim], titulo, "Toque em qualquer botão para ler");
    } else if (passoAnim < 15) {
      int pino = passoAnim - 9;
      aplicarMascaraDireta(1 << pino, "Vitrine • Demonstração Tátil", "Onda suave • Pino " + String(pino + 1));
    } else {
      repousarTodos(true);
      labelAtual = "Vitrine • Em Espera (4 min)";
      subLabelAtual = "Próximo ciclo automático em 4 minutos";
    }

    passoAnim = (passoAnim + 1) % 16;
  }
}

// ================= COMUNICAÇÃO WEB SERIAL (USB) =================
// Protocolo serial:
//   Host -> ESP : "INFO\n"                     | ESP -> Host : "ID:<id>|BYTES:<n>"
//   Host -> ESP : "TRANSFER:<bytes>[:<crc32>]\n"
//   ESP -> Host : "READY" -> envio dos bytes brutos -> "OK:TRANSFERIDO|ID:<id>"
//   Códigos de erro: ERR:TAMANHO_INVALIDO | ERR:SEM_ESPACO | ERR:FLASH | ERR:TIMEOUT | ERR:CRC
void receberLivroPorSerial(const String& argumentos) {
  const int separador = argumentos.indexOf(':');
  const String textoBytes = (separador >= 0) ? argumentos.substring(0, separador) : argumentos;
  const size_t bytesEsperados = (size_t)textoBytes.toInt();
  const bool verificarCrc = (separador >= 0);
  const uint32_t crcEsperado = verificarCrc
      ? (uint32_t)strtoul(argumentos.substring(separador + 1).c_str(), nullptr, 16)
      : 0;

  if (bytesEsperados == 0 || bytesEsperados > TAMANHO_MAXIMO_LIVRO) {
    Serial.println("ERR:TAMANHO_INVALIDO");
    return;
  }

  LittleFS.remove(ARQUIVO_TEMPORARIO);
  if (LittleFS.totalBytes() - LittleFS.usedBytes() < bytesEsperados) {
    Serial.println("ERR:SEM_ESPACO");
    return;
  }

  ultimaAtividadeUsuario = millis();
  animacaoContinua = 0;
  modoAutomatico = false;
  modoDev = 0;
  repousarTodos(true);

  // Grava em arquivo temporário antes de substituir o livro ativo na Flash
  File arquivoTemporario = LittleFS.open(ARQUIVO_TEMPORARIO, "w");
  if (!arquivoTemporario) {
    Serial.println("ERR:FLASH");
    return;
  }
  Serial.println("READY");

  size_t recebidos = 0;
  uint32_t crcCalculado = 0;
  bool falhaDeEscrita = false;
  unsigned long limiteDeTempo = millis() + 8000;
  uint8_t bloco[64];

  while (recebidos < bytesEsperados && millis() < limiteDeTempo) {
    const int disponiveis = Serial.available();
    if (disponiveis > 0) {
      size_t aLer = min((size_t)disponiveis, min(sizeof(bloco), bytesEsperados - recebidos));
      aLer = Serial.readBytes(bloco, aLer);
      if (arquivoTemporario.write(bloco, aLer) != aLer) {
        falhaDeEscrita = true;
        break;
      }
      crcCalculado = atualizarCrc32(crcCalculado, bloco, aLer);
      recebidos += aLer;
      limiteDeTempo = millis() + 3000;
    } else {
      delay(1);
    }
  }
  arquivoTemporario.close();

  const char* erro = nullptr;
  if (falhaDeEscrita)                                   erro = "ERR:FLASH";
  else if (recebidos != bytesEsperados)                 erro = "ERR:TIMEOUT";
  else if (verificarCrc && crcCalculado != crcEsperado) erro = "ERR:CRC";

  if (erro != nullptr) {
    LittleFS.remove(ARQUIVO_TEMPORARIO);
    Serial.println(erro);
    if (animacaoContinua == 0) mostrarCelulaAtual();
    return;
  }

  bool trocou = LittleFS.rename(ARQUIVO_TEMPORARIO, ARQUIVO_LIVRO);
  if (!trocou) {
    LittleFS.remove(ARQUIVO_LIVRO);
    trocou = LittleFS.rename(ARQUIVO_TEMPORARIO, ARQUIVO_LIVRO);
  }
  if (!trocou) {
    Serial.println("ERR:FLASH");
    return;
  }

  prefs.putUInt("pos", 0);
  carregarLivroDaFlash();
  feedbackTransferenciaConcluida();

  Serial.print("OK:TRANSFERIDO|ID:");
  Serial.println(obterDeviceID());

  mostrarCelulaAtual();
}

void processarWebSerial() {
  if (!Serial.available()) return;
  String comando = Serial.readStringUntil('\n');
  comando.trim();

  if (comando == "INFO") {
    Serial.print("ID:");
    Serial.print(obterDeviceID());
    Serial.print("|BYTES:");
    Serial.println(temLivroUsuario ? tamanhoLivro : 0);
  }
  else if (comando.startsWith("TRANSFER:")) {
    receberLivroPorSerial(comando.substring(9));
  }
}

// ================= INTERFACE HTML DO PAINEL WEB DESENVOLVEDOR =================
const char HTML_DEV[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="pt-BR">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>LiBraille • Console Desenvolvedor</title>
  <style>
    :root {
      --navy: #0F172A;
      --offwhite: #FDFBF7;
      --gold: #D9B03F;
      --purple: #3F0157;
      --card: #162038;
      --border: rgba(253, 251, 247, 0.16);
    }
    * { box-sizing: border-box; margin: 0; padding: 0; }
    body {
      font-family: system-ui, -apple-system, sans-serif;
      background: var(--navy);
      color: var(--offwhite);
      padding: 16px;
      line-height: 1.5;
    }
    .wrap { max-width: 960px; margin: 0 auto; }
    header {
      background: linear-gradient(135deg, var(--purple), var(--navy));
      border: 2px solid var(--gold);
      border-radius: 16px;
      padding: 20px;
      text-align: center;
      margin-bottom: 20px;
    }
    header h1 { font-size: 1.4rem; color: var(--offwhite); }
    header p { font-size: 0.85rem; color: var(--gold); margin-top: 4px; font-family: monospace; }

    .grid-top {
      display: grid;
      grid-template-columns: 330px 1fr;
      gap: 18px;
      margin-bottom: 18px;
    }
    @media (max-width: 740px) { .grid-top { grid-template-columns: 1fr; } }

    .box {
      background: var(--card);
      border: 1px solid var(--border);
      border-radius: 16px;
      padding: 18px;
    }
    .box h2 {
      font-size: 0.95rem;
      color: var(--gold);
      margin-bottom: 12px;
      text-transform: uppercase;
      letter-spacing: 0.05em;
    }

    .mirror-box {
      background: var(--offwhite);
      color: var(--navy);
      border: 3px solid var(--purple);
      text-align: center;
      display: flex;
      flex-direction: column;
      justify-content: space-between;
    }
    .mirror-box h2 { color: var(--purple); margin-bottom: 6px; }
    .cell {
      display: grid;
      grid-template-columns: repeat(2, 46px);
      gap: 12px 22px;
      justify-content: center;
      background: var(--navy);
      padding: 16px;
      border-radius: 14px;
      width: fit-content;
      margin: 6px auto 10px;
      border: 2px solid var(--gold);
    }
    .pin {
      width: 46px; height: 46px;
      border-radius: 50%;
      background: #1e293b;
      border: 2px solid #475569;
      color: #94a3b8;
      display: flex; align-items: center; justify-content: center;
      font-weight: 800; font-size: 0.95rem;
      transition: all 0.12s ease;
    }
    .pin.up {
      background: var(--gold);
      color: var(--navy);
      border-color: var(--offwhite);
      transform: scale(1.1);
      box-shadow: 0 0 16px rgba(217, 176, 63, 0.9);
    }

    .hw-btns-wrap {
      background: var(--navy);
      border: 1.5px solid var(--purple);
      border-radius: 10px;
      padding: 8px 10px;
      margin-bottom: 10px;
    }
    .hw-btns-title {
      font-size: 0.65rem;
      text-transform: uppercase;
      letter-spacing: 0.06em;
      color: #94a3b8;
      margin-bottom: 6px;
      font-weight: 700;
    }
    .hw-btns {
      display: grid;
      grid-template-columns: repeat(3, 1fr);
      gap: 8px;
    }
    .hw-btn {
      background: #1e293b;
      border: 1.5px solid #475569;
      color: #cbd5e1;
      border-radius: 8px;
      padding: 6px 4px;
      font-size: 0.72rem;
      font-weight: 800;
      transition: all 0.08s ease;
    }
    .hw-btn.pressed {
      background: var(--gold);
      color: var(--navy);
      border-color: var(--offwhite);
      transform: scale(0.95);
      box-shadow: 0 0 12px rgba(217, 176, 63, 0.85);
    }

    .decoded-card {
      background: rgba(63, 1, 87, 0.08);
      border: 1.5px solid var(--purple);
      border-radius: 10px;
      padding: 10px 12px;
      margin-top: 2px;
    }
    .decoded-tag {
      font-size: 0.68rem;
      font-weight: 800;
      text-transform: uppercase;
      letter-spacing: 0.06em;
      color: var(--purple);
      opacity: 0.8;
    }
    .mirror-label {
      font-weight: 800;
      font-size: 1.15rem;
      color: var(--purple);
      margin-top: 2px;
    }
    .mirror-sub {
      font-size: 0.76rem;
      color: #334155;
      margin-top: 4px;
    }
    .mirror-mode {
      font-size: 0.75rem;
      font-weight: 700;
      color: var(--navy);
      margin-top: 8px;
    }

    textarea {
      width: 100%;
      min-height: 82px;
      background: var(--offwhite);
      color: var(--navy);
      border: 2px solid var(--purple);
      border-radius: 10px;
      padding: 10px 12px;
      font-size: 1rem;
      font-family: inherit;
      resize: vertical;
      margin-bottom: 10px;
    }
    .hint { font-size: 0.78rem; color: rgba(253,251,247,0.7); margin-bottom: 10px; }

    .btn-grid {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(155px, 1fr));
      gap: 10px;
    }
    button {
      background: var(--purple);
      color: var(--offwhite);
      border: 1px solid var(--gold);
      border-radius: 10px;
      padding: 12px 10px;
      font-weight: 700;
      font-size: 0.85rem;
      cursor: pointer;
      transition: transform 0.1s, opacity 0.15s;
    }
    button:active { transform: scale(0.97); }
    button.gold { background: var(--gold); color: var(--navy); border-color: var(--offwhite); }
    button.dark { background: var(--navy); border-color: var(--border); }
    button.danger { background: #7f1d1d; border-color: #fca5a5; }
    button:disabled { opacity: 0.45; cursor: not-allowed; }

    .speed-box {
      margin-top: 14px;
      padding-top: 12px;
      border-top: 1px solid var(--border);
    }
    .speed-header {
      display: flex;
      justify-content: space-between;
      font-size: 0.85rem;
      margin-bottom: 6px;
    }
    .speed-slider {
      width: 100%;
      accent-color: var(--gold);
      cursor: pointer;
    }

    .cal-grid {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(270px, 1fr));
      gap: 12px;
      margin-bottom: 14px;
    }
    .cal-card {
      background: var(--navy);
      border: 1px solid var(--border);
      border-radius: 12px;
      padding: 12px;
    }
    .cal-card-head {
      display: flex;
      justify-content: space-between;
      align-items: center;
      margin-bottom: 10px;
      border-bottom: 1px solid var(--border);
      padding-bottom: 6px;
    }
    .cal-card-head strong { color: var(--gold); font-size: 0.92rem; }
    .cal-card-head span { font-size: 0.72rem; color: #94a3b8; font-family: monospace; }
    .cal-row {
      display: flex;
      align-items: center;
      justify-content: space-between;
      gap: 6px;
      margin-bottom: 8px;
      font-size: 0.8rem;
    }
    .cal-row:last-child { margin-bottom: 0; }
    .cal-row label { flex: 1; color: rgba(253, 251, 247, 0.85); }
    .cal-ctrl {
      display: flex;
      align-items: center;
      gap: 4px;
    }
    .cal-ctrl button {
      padding: 5px 9px;
      font-size: 0.8rem;
      border-radius: 6px;
      background: #1e293b;
      border-color: #475569;
    }
    .cal-ctrl button.test-btn {
      background: var(--purple);
      border-color: var(--gold);
      padding: 5px 8px;
      font-size: 0.74rem;
    }
    .cal-ctrl input {
      width: 56px;
      text-align: center;
      background: var(--offwhite);
      color: var(--navy);
      border: 1.5px solid var(--gold);
      border-radius: 6px;
      padding: 4px;
      font-weight: 800;
      font-size: 0.85rem;
    }
    .cal-actions {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(190px, 1fr));
      gap: 10px;
    }
    .cpp-export-box {
      display: none;
      margin-top: 12px;
      background: #090e1a;
      border: 1.5px solid var(--gold);
      border-radius: 10px;
      padding: 10px 12px;
    }
    .cpp-export-box pre {
      font-family: monospace;
      font-size: 0.82rem;
      color: #fde68a;
      white-space: pre-wrap;
      user-select: all;
    }

    .ref-grid {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(210px, 1fr));
      gap: 12px;
    }
    .ref-card {
      background: var(--navy);
      border: 1px solid var(--border);
      border-radius: 12px;
      padding: 12px 14px;
    }
    .ref-card h3 {
      font-size: 0.88rem;
      color: var(--gold);
      margin-bottom: 8px;
      border-bottom: 1px solid var(--border);
      padding-bottom: 4px;
    }
    .ref-card ul {
      list-style: none;
      font-size: 0.8rem;
      color: rgba(253, 251, 247, 0.9);
    }
    .ref-card li {
      margin-bottom: 6px;
      padding-left: 10px;
      border-left: 2px solid var(--purple);
    }
    .ref-card strong { color: var(--gold); }

    .toast {
      margin-top: 10px;
      font-size: 0.82rem;
      color: var(--gold);
      min-height: 20px;
    }
  </style>
</head>
<body>
<div class="wrap">
  <header>
    <h1>LiBraille • Console Desenvolvedor &amp; Espelhamento</h1>
    <p id="devId">Conectando ao hardware...</p>
  </header>

  <div class="grid-top">
    <div class="box mirror-box">
      <h2>Espelhamento ao Vivo</h2>
      <div class="cell">
        <div class="pin" id="p1">1</div><div class="pin" id="p4">4</div>
        <div class="pin" id="p2">2</div><div class="pin" id="p5">5</div>
        <div class="pin" id="p3">3</div><div class="pin" id="p6">6</div>
      </div>

      <div class="hw-btns-wrap">
        <div class="hw-btns-title">Botões Físicos (Tempo Real)</div>
        <div class="hw-btns">
          <div class="hw-btn" id="hwB1">◀ B1</div>
          <div class="hw-btn" id="hwB2">● B2</div>
          <div class="hw-btn" id="hwB3">B3 ▶</div>
        </div>
      </div>

      <div class="decoded-card">
        <div class="decoded-tag">Significado na Cela Física</div>
        <div class="mirror-label" id="lblCela">Carregando...</div>
        <div class="mirror-sub" id="lblSub">Aguardando leitura</div>
      </div>

      <div class="mirror-mode" id="lblModo">Modo: Manual</div>
    </div>

    <div class="box">
      <h2>Enviar Texto ao Vivo (Quando Pausado)</h2>
      <p class="hint">Digite letras (maiúsculas ou minúsculas), números e pontuações (. , ; : ? ! -) para demonstrar na hora no protótipo.</p>
      <textarea id="txtLive" placeholder="Ex: Olá! Teste 2026."></textarea>
      <button class="gold" id="btnEnviarTxt" onclick="enviarTexto()" style="width:100%">Enviar Texto para o Dispositivo</button>
      <div class="toast" id="msgStatus"></div>
    </div>
  </div>

  <div class="box" style="margin-bottom:18px">
    <h2>Comandos de Leitura &amp; Memória</h2>
    <div class="btn-grid">
      <button onclick="cmd('prev')">◀ Anterior (-1)</button>
      <button class="gold" onclick="cmd('playpause')">⏯ Play / Pause</button>
      <button onclick="cmd('next')">Avançar (+1) ▶</button>
      <button class="dark" onclick="cmd('prevword')">⏮ Início Palavra</button>
      <button class="dark" onclick="cmd('nextword')">Próx. Palavra ⏭</button>
      <button class="dark" onclick="cmd('bookmark')">🔖 Salvar Bookmark</button>
      <button class="dark" onclick="cmd('progress')">📊 Barra Progresso</button>
      <button class="dark" onclick="cmd('az')">🔤 Modo Letras (A–Z)</button>
      <button class="dark" onclick="cmd('num')">🔢 Números (0–9)</button>
      <button class="dark" onclick="cmd('pocket')">🛡 Modo Bolso (OFF)</button>
      <button class="danger" onclick="if(confirm('Apagar livro salvo na Flash?')) cmd('clearfile')">🗑 Apagar Livro</button>
    </div>

    <div class="speed-box">
      <div class="speed-header">
        <span>Velocidade da Leitura Automática (0.5s rápido ↔ 4.0s lento):</span>
        <strong id="lblSpeed" style="color:var(--gold)">1.5s / cela</strong>
      </div>
      <input type="range" id="rngSpeed" class="speed-slider" min="500" max="4000" step="100" value="1500"
             oninput="document.getElementById('lblSpeed').innerText = (this.value/1000).toFixed(1) + 's / cela'"
             onchange="ajustarVelocidade(this.value)">
    </div>
  </div>

  <div class="box" style="margin-bottom:18px">
    <h2>Modo Vitrine, Animações Contínuas &amp; Easter Eggs</h2>
    <p class="hint" id="hintVitrine">Quando ativado, o Modo Vitrine inicia após 3 min de inatividade e repete ciclos a cada 4 min.</p>
    <div class="btn-grid">
      <button id="btnVitrine" class="gold" onclick="cmd('toggle_vitrine')">🏛 Vitrine: ATIVADA</button>
      <button onclick="cmd('wave_loop')">〰 Ondinhas Contínuas</button>
      <button onclick="cmd('heartbeat')">💓 Batimento Cardíaco</button>
      <button onclick="cmd('rain')">🌧 Chuva Aleatória</button>
      <button class="dark" onclick="cmd('dice')">🎲 Dado Tátil (1–6)</button>
      <button class="dark" onclick="cmd('secret')">✨ Frase Secreta Equipe</button>
    </div>
  </div>

  <div class="box" style="margin-bottom:18px">
    <h2>Calibragem Manual dos Servos (PWM 150–550)</h2>
    <p class="hint">Ajuste o pulso PWM de cada pino e sinta o movimento na hora. Clique em <strong>Salvar na Flash</strong> para manter após desligar.</p>
    <div class="cal-grid" id="calGrid"></div>
    <div class="cal-actions">
      <button class="gold" onclick="salvarCalibragem()">💾 Salvar Calibragem na Flash</button>
      <button onclick="copiarArraysCpp()">📋 Copiar Código C++</button>
      <button class="dark" onclick="testarTodosCalibrados()">↕ Testar Todos (Subir/Descer)</button>
      <button class="danger" onclick="if(confirm('Restaurar valores padrão de fábrica?')) resetarCalibragem()">↺ Restaurar Padrão</button>
    </div>
    <div class="cpp-export-box" id="cppExportBox">
      <pre id="cppExportCode"></pre>
    </div>
  </div>

  <div class="box" style="margin-bottom:18px">
    <h2>Guia Rápido dos Botões Físicos (Hardware)</h2>
    <div class="ref-grid">
      <div class="ref-card">
        <h3>◀ B1 • Esquerdo (GPIO 2)</h3>
        <ul>
          <li><strong>Toque rápido (Manual):</strong> Volta 1 cela.</li>
          <li><strong>Segurar 0,7s (Manual):</strong> Volta ao início da palavra.</li>
          <li><strong>Toque rápido (Auto):</strong> Diminui velocidade (+0,3s).</li>
          <li><strong>3 toques rápidos:</strong> Frase secreta da equipe.</li>
        </ul>
      </div>
      <div class="ref-card">
        <h3>● B2 • Central Liso (GPIO 3)</h3>
        <ul>
          <li><strong>Toque rápido:</strong> Alterna Play / Pause.</li>
          <li><strong>2 toques rápidos:</strong> Salva Bookmark (em pausa).</li>
          <li><strong>Segurar 1,4s:</strong> Mostra barra de progresso (1–6 pinos).</li>
          <li><strong>Segurar 10s:</strong> Apaga livro e entra na Vitrine.</li>
        </ul>
      </div>
      <div class="ref-card">
        <h3>B3 ▶ • Direito (GPIO 4)</h3>
        <ul>
          <li><strong>Toque rápido (Manual):</strong> Avança 1 cela.</li>
          <li><strong>Segurar 0,7s (Manual):</strong> Pula para próxima palavra.</li>
          <li><strong>Toque rápido (Auto):</strong> Aumenta velocidade (-0,3s).</li>
        </ul>
      </div>
      <div class="ref-card">
        <h3>⚡ Combinações &amp; Gerais</h3>
        <ul>
          <li><strong>B1 + B3 juntos:</strong> Dado Tátil (sorteia 1 a 6).</li>
          <li><strong>B1 + B2 + B3 juntos:</strong> Modo Bolso (desliga servos).</li>
          <li><strong>Qualquer botão:</strong> Sai da Vitrine ou Modo Bolso.</li>
        </ul>
      </div>
    </div>
  </div>

  <div class="box">
    <h2>Atualização de Firmware sem Cabo (OTA)</h2>
    <form method="POST" action="/update" enctype="multipart/form-data" style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">
      <input type="file" name="update" accept=".bin" required style="color:var(--offwhite);flex:1">
      <button type="submit" class="gold">Atualizar .bin</button>
    </form>
  </div>
</div>

<script>
  const CANAIS_PCA = [0, 1, 2, 3, 4, 6];
  let calCarregada = false;

  function montarCardsCalibragem() {
    const grid = document.getElementById('calGrid');
    let html = '';
    for (let i = 0; i < 6; i++) {
      html += `
        <div class="cal-card">
          <div class="cal-card-head">
            <strong>Pino ${i + 1}</strong>
            <span>Canal PCA #${CANAIS_PCA[i]}</span>
          </div>
          <div class="cal-row">
            <label>Repouso:</label>
            <div class="cal-ctrl">
              <button onclick="ajustarCal(${i}, 'rep', -2)">-2</button>
              <input type="number" id="rep_${i}" min="150" max="550" value="300" onchange="aplicarCalInput(${i}, 'rep')">
              <button onclick="ajustarCal(${i}, 'rep', 2)">+2</button>
              <button class="test-btn" onclick="aplicarCalInput(${i}, 'rep')">Testar</button>
            </div>
          </div>
          <div class="cal-row">
            <label>Elevação:</label>
            <div class="cal-ctrl">
              <button onclick="ajustarCal(${i}, 'ele', -2)">-2</button>
              <input type="number" id="ele_${i}" min="150" max="550" value="350" onchange="aplicarCalInput(${i}, 'ele')">
              <button onclick="ajustarCal(${i}, 'ele', 2)">+2</button>
              <button class="test-btn" onclick="aplicarCalInput(${i}, 'ele')">Testar</button>
            </div>
          </div>
        </div>
      `;
    }
    grid.innerHTML = html;
  }

  function atualizarPreviewCpp() {
    const reps = [];
    const eles = [];
    for (let i = 0; i < 6; i++) {
      reps.push(parseInt(document.getElementById(`rep_${i}`).value || 300));
      eles.push(parseInt(document.getElementById(`ele_${i}`).value || 350));
    }
    const codigo =
      `const int PADRAO_REPOUSO[6]  = {${reps.join(', ')}};\n` +
      `const int PADRAO_ELEVACAO[6] = {${eles.join(', ')}};`;
    document.getElementById('cppExportCode').innerText = codigo;
    return codigo;
  }

  function copiarArraysCpp() {
    const codigo = atualizarPreviewCpp();
    const box = document.getElementById('cppExportBox');
    box.style.display = 'block';

    const tmp = document.createElement('textarea');
    tmp.value = codigo;
    tmp.style.position = 'fixed';
    tmp.style.opacity = '0';
    document.body.appendChild(tmp);
    tmp.select();
    tmp.setSelectionRange(0, 99999);

    let copiado = false;
    try {
      copiado = document.execCommand('copy');
    } catch (e) {}
    document.body.removeChild(tmp);

    if (!copiado && navigator.clipboard) {
      navigator.clipboard.writeText(codigo).catch(() => {});
    }

    document.getElementById('msgStatus').innerText = 'Arrays PULSO_REPOUSO e PULSO_ELEVACAO copiados em C++!';
  }

  async function ajustarCal(idx, tipo, delta) {
    const inp = document.getElementById(`${tipo}_${idx}`);
    let val = parseInt(inp.value || 300) + delta;
    val = Math.max(150, Math.min(550, val));
    inp.value = val;
    atualizarPreviewCpp();
    await enviarCalServo(idx, tipo, val);
  }

  async function aplicarCalInput(idx, tipo) {
    const inp = document.getElementById(`${tipo}_${idx}`);
    let val = parseInt(inp.value || 300);
    val = Math.max(150, Math.min(550, val));
    inp.value = val;
    atualizarPreviewCpp();
    await enviarCalServo(idx, tipo, val);
  }

  async function enviarCalServo(idx, tipo, val) {
    const res = await fetch(`/api/cal?p=${idx}&t=${tipo}&v=${val}`);
    const txt = await res.text();
    document.getElementById('msgStatus').innerText = txt;
  }

  async function salvarCalibragem() {
    const res = await fetch('/api/cal?action=save');
    const txt = await res.text();
    document.getElementById('msgStatus').innerText = txt;
  }

  async function resetarCalibragem() {
    const res = await fetch('/api/cal?action=reset');
    const txt = await res.text();
    document.getElementById('msgStatus').innerText = txt;
    calCarregada = false;
    atualizarEspelho();
  }

  async function testarTodosCalibrados() {
    const res = await fetch('/api/cal?action=testall');
    const txt = await res.text();
    document.getElementById('msgStatus').innerText = txt;
  }

  async function cmd(nome) {
    const res = await fetch('/api/cmd?c=' + nome);
    const txt = await res.text();
    document.getElementById('msgStatus').innerText = txt;
    atualizarEspelho();
  }

  async function ajustarVelocidade(ms) {
    const res = await fetch('/api/cmd?c=speed&v=' + ms);
    const txt = await res.text();
    document.getElementById('msgStatus').innerText = txt;
  }

  async function enviarTexto() {
    const val = document.getElementById('txtLive').value.trim();
    if (!val) return;
    const res = await fetch('/api/text?t=' + encodeURIComponent(val));
    const txt = await res.text();
    document.getElementById('msgStatus').innerText = txt;
    atualizarEspelho();
  }

  async function atualizarEspelho() {
    try {
      const res = await fetch('/api/state');
      const data = await res.json();
      const statusArq = data.hasBook ? 'Livro na memória' : 'Sem livro salvo';
      document.getElementById('devId').innerText = `ID: ${data.id} • ${statusArq} • Posição: ${data.idx + 1}/${data.total}`;
      document.getElementById('lblCela').innerText = data.label;
      document.getElementById('lblSub').innerText = data.sub;
      document.getElementById('lblModo').innerText = `Status: ${data.auto ? 'Leitura Automática' : 'Pausado (Manual)'}`;

      document.getElementById('hwB1').classList.toggle('pressed', !!data.b1);
      document.getElementById('hwB2').classList.toggle('pressed', !!data.b2);
      document.getElementById('hwB3').classList.toggle('pressed', !!data.b3);

      if (!calCarregada && data.rep && data.ele) {
        for (let i = 0; i < 6; i++) {
          document.getElementById(`rep_${i}`).value = data.rep[i];
          document.getElementById(`ele_${i}`).value = data.ele[i];
        }
        atualizarPreviewCpp();
        calCarregada = true;
      }

      const btnV = document.getElementById('btnVitrine');
      const hintV = document.getElementById('hintVitrine');
      if (data.vitrineEnabled) {
        btnV.className = 'gold';
        btnV.innerText = '🏛 Vitrine: ATIVADA';
        hintV.innerText = 'Modo Vitrine ATIVADO: inicia após 3 min de inatividade e repete ciclos a cada 4 min.';
      } else {
        btnV.className = 'dark';
        btnV.innerText = '🏛 Vitrine: DESATIVADA';
        hintV.innerText = 'Modo Vitrine DESATIVADO: o dispositivo nunca entrará automaticamente na vitrine.';
      }

      const rng = document.getElementById('rngSpeed');
      if (document.activeElement !== rng && data.speed) {
        rng.value = data.speed;
        document.getElementById('lblSpeed').innerText = (data.speed / 1000).toFixed(1) + 's / cela';
      }

      const btnTxt = document.getElementById('btnEnviarTxt');
      btnTxt.disabled = data.auto;
      btnTxt.innerText = data.auto
        ? 'Pause o dispositivo para enviar texto ao vivo'
        : 'Enviar Texto para o Dispositivo';

      for (let i = 0; i < 6; i++) {
        const ativo = (data.mask >> i) & 1;
        const el = document.getElementById('p' + (i + 1));
        if (ativo) el.classList.add('up');
        else el.classList.remove('up');
      }
    } catch (e) {}
  }

  montarCardsCalibragem();
  setInterval(atualizarEspelho, 180);
  atualizarEspelho();
</script>
</body>
</html>
)rawliteral";

// ================= ROTAS HTTP E ACCESS POINT WI-FI =================
void iniciarWifiPadrao() {
  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  WiFi.softAP(WIFI_DEV_SSID, WIFI_DEV_SENHA, 6, 0, 4);

  server.on("/", []() { server.send_P(200, "text/html", HTML_DEV); });

  server.on("/api/state", []() {
    size_t total = (modoDev == 1) ? 26 : ((modoDev == 2) ? 11 : tamanhoLivro);
    String safeLabel = labelAtual;
    safeLabel.replace("\"", "\\\"");

    bool pB1 = (digitalRead(BTN_ANTERIOR) == LOW);
    bool pB2 = (digitalRead(BTN_PAUSE) == LOW);
    bool pB3 = (digitalRead(BTN_AVANCAR) == LOW);

    String repArr = "[";
    String eleArr = "[";
    for (int i = 0; i < 6; i++) {
      repArr += String(PULSO_REPOUSO[i]) + (i < 5 ? "," : "");
      eleArr += String(PULSO_ELEVACAO[i]) + (i < 5 ? "," : "");
    }
    repArr += "]";
    eleArr += "]";

    String json = "{";
    json += "\"id\":\"" + obterDeviceID() + "\",";
    json += "\"mask\":" + String(mascaraAtual) + ",";
    json += "\"label\":\"" + safeLabel + "\",";
    json += "\"sub\":\"" + subLabelAtual + "\",";
    json += "\"auto\":" + String(modoAutomatico ? "true" : "false") + ",";
    json += "\"hasBook\":" + String(temLivroUsuario ? "true" : "false") + ",";
    json += "\"vitrineEnabled\":" + String(vitrineHabilitada ? "true" : "false") + ",";
    json += "\"b1\":" + String(pB1 ? "true" : "false") + ",";
    json += "\"b2\":" + String(pB2 ? "true" : "false") + ",";
    json += "\"b3\":" + String(pB3 ? "true" : "false") + ",";
    json += "\"rep\":" + repArr + ",";
    json += "\"ele\":" + eleArr + ",";
    json += "\"idx\":" + String(indiceAtual) + ",";
    json += "\"total\":" + String(total) + ",";
    json += "\"speed\":" + String(intervaloAutoMs);
    json += "}";
    server.send(200, "application/json", json);
  });

  server.on("/api/cal", []() {
    ultimaAtividadeUsuario = millis();
    String action = server.arg("action");

    if (action == "save") {
      salvarCalibragemNaFlash();
      repousarTodos(false);
      mostrarCelulaAtual();
      server.send(200, "text/plain", "Calibragem salva permanentemente na Flash!");
      return;
    }
    if (action == "reset") {
      restaurarCalibragemPadrao();
      repousarTodos(false);
      mostrarCelulaAtual();
      server.send(200, "text/plain", "Valores padrão restaurados!");
      return;
    }
    if (action == "testall") {
      animacaoContinua = 0;
      modoAutomatico = false;
      labelAtual = "Teste de Calibragem";
      subLabelAtual = "Elevando todos os 6 pinos...";
      moverSuavePara(PULSO_ELEVACAO);
      delay(1200);
      repousarTodos(false);
      mostrarCelulaAtual();
      server.send(200, "text/plain", "Teste completo nos 6 pinos executado!");
      return;
    }

    int p = server.arg("p").toInt();
    String t = server.arg("t");
    int v = constrain(server.arg("v").toInt(), 150, 550);

    if (p < 0 || p > 5) {
      server.send(400, "text/plain", "Pino inválido.");
      return;
    }

    if (t == "rep") {
      PULSO_REPOUSO[p] = v;
      moverServoIndividualCalibragem(p, v, false);
      server.send(200, "text/plain", "Pino " + String(p + 1) + " • Repouso = " + String(v));
    } else if (t == "ele") {
      PULSO_ELEVACAO[p] = v;
      moverServoIndividualCalibragem(p, v, true);
      server.send(200, "text/plain", "Pino " + String(p + 1) + " • Elevação = " + String(v));
    } else {
      server.send(400, "text/plain", "Tipo inválido.");
    }
  });

  server.on("/api/text", []() {
    if (modoAutomatico) {
      server.send(409, "text/plain", "Pause o dispositivo antes de enviar um novo texto.");
      return;
    }
    String t = server.arg("t");
    if (t.length() == 0) {
      server.send(400, "text/plain", "Texto vazio.");
      return;
    }
    ultimaAtividadeUsuario = millis();
    animacaoContinua = 0;
    if (!carregarTextoLivre(t)) {
      server.send(413, "text/plain", "Texto longo demais (máx. 2000 caracteres) ou sem memória.");
      return;
    }
    feedbackTrocaModo();
    mostrarCelulaAtual();
    server.send(200, "text/plain", "Texto carregado! (" + String(tamanhoLivro) + " celas)");
  });

  server.on("/api/cmd", []() {
    String c = server.arg("c");
    ultimaAtividadeUsuario = millis();
    animacaoContinua = 0;

    if (c == "next") { avancarCelula(); }
    else if (c == "prev") { retrocederCelula(); }
    else if (c == "playpause") {
      modoAutomatico = !modoAutomatico;
      ultimoAvancoAuto = millis();
      feedbackTrocaModo();
      mostrarCelulaAtual();
    }
    else if (c == "speed") {
      long v = server.arg("v").toInt();
      if (v >= 500 && v <= 4000) {
        intervaloAutoMs = (unsigned long)v;
        feedbackTrocaModo();
        server.send(200, "text/plain", "Velocidade ajustada para " + String(intervaloAutoMs / 1000.0, 1) + "s / cela");
        return;
      }
    }
    else if (c == "nextword") { pularProximaPalavra(); }
    else if (c == "prevword") { voltarInicioPalavra(); }
    else if (c == "bookmark") {
      if (!modoAutomatico && temLivroUsuario) {
        prefs.putUInt("pos", indiceAtual);
        feedbackBookmarkSalvo();
        mostrarCelulaAtual();
      } else {
        server.send(200, "text/plain", "Envie um livro e pause antes de salvar bookmark.");
        return;
      }
    }
    else if (c == "progress") { feedbackBarraProgresso(); mostrarCelulaAtual(); }
    else if (c == "az") {
      modoAutomatico = false;
      modoDev = (modoDev == 1) ? 0 : 1;
      indiceAtual = 0;
      feedbackTrocaModo();
      mostrarCelulaAtual();
    }
    else if (c == "num") {
      modoAutomatico = false;
      modoDev = (modoDev == 2) ? 0 : 2;
      indiceAtual = 0;
      feedbackTrocaModo();
      mostrarCelulaAtual();
    }
    else if (c == "toggle_vitrine") {
      vitrineHabilitada = !vitrineHabilitada;
      prefs.putBool("vitrine", vitrineHabilitada);
      if (vitrineHabilitada) {
        ultimaAtividadeUsuario = millis();
        feedbackTrocaModo();
        mostrarCelulaAtual();
        server.send(200, "text/plain", "Modo Vitrine ATIVADO (inicia após 3 min de inatividade).");
      } else {
        animacaoContinua = 0;
        feedbackTrocaModo();
        mostrarCelulaAtual();
        server.send(200, "text/plain", "Modo Vitrine DESATIVADO.");
      }
      return;
    }
    else if (c == "wave_loop") {
      modoAutomatico = false;
      animacaoContinua = 1;
      passoAnim = 0;
    }
    else if (c == "heartbeat") {
      modoAutomatico = false;
      animacaoContinua = 2;
      passoAnim = 0;
    }
    else if (c == "rain") {
      modoAutomatico = false;
      animacaoContinua = 3;
    }
    else if (c == "dice") {
      rodarDadoTatil();
    }
    else if (c == "secret") {
      modoAutomatico = false;
      carregarTextoLivre("Equipe LiBraille PROA 2026!");
      feedbackTrocaModo();
      mostrarCelulaAtual();
    }
    else if (c == "pocket") {
      modoAutomatico = false;
      modoBolso = true;
      labelAtual = "Modo Bolso (Desligado)";
      subLabelAtual = "Servos recolhidos e sem energia";
      repousarTodos(true);
    }
    else if (c == "clearfile") {
      apagarLivroSalvo();
    }
    server.send(200, "text/plain", "Comando executado: " + c);
  });

  server.on("/update", HTTP_GET, []() {
    if (!OTA_HABILITADO) {
      server.send(403, "text/plain", "OTA desabilitado neste firmware.");
      return;
    }
    animacaoContinua = 0;
    repousarTodos(true);
    server.send_P(200, "text/html", HTML_DEV);
  });
  server.on("/update", HTTP_POST, []() {
    if (!OTA_HABILITADO) {
      server.send(403, "text/plain", "OTA desabilitado neste firmware.");
      return;
    }
    server.send(200, "text/plain", Update.hasError() ? "ERRO" : "OK! Reiniciando...");
    delay(500);
    ESP.restart();
  }, []() {
    if (!OTA_HABILITADO) return;
    HTTPUpload& up = server.upload();
    if (up.status == UPLOAD_FILE_START) Update.begin(UPDATE_SIZE_UNKNOWN);
    else if (up.status == UPLOAD_FILE_WRITE) Update.write(up.buf, up.currentSize);
    else if (up.status == UPLOAD_FILE_END) Update.end(true);
  });

  server.begin();
}

// ================= SETUP E LOOP PRINCIPAL =================
void setup() {
  Serial.setRxBufferSize(4096); // Buffer de recepção serial para transferência de arquivos
  Serial.begin(115200);
  delay(500);
  randomSeed(analogRead(0));

  pinMode(BTN_ANTERIOR, INPUT_PULLUP);
  pinMode(BTN_PAUSE, INPUT_PULLUP);
  pinMode(BTN_AVANCAR, INPUT_PULLUP);

  LittleFS.begin(true);
  if (LittleFS.exists(ARQUIVO_TEMPORARIO)) LittleFS.remove(ARQUIVO_TEMPORARIO);
  prefs.begin("libraille", false);
  vitrineHabilitada = prefs.getBool("vitrine", true);
  carregarCalibragemDaFlash();

  for (int i = 0; i < 6; i++) pulsoAtual[i] = PULSO_REPOUSO[i];

  Wire.begin(PINO_SDA, PINO_SCL);
  Wire.beginTransmission(0x40);
  if (Wire.endTransmission() == 0) {
    pcaOk = true;
    pca.begin();
    pca.setPWMFreq(50);
    delay(50);

    inicializarServosEscalonado();
    if (AUTOTESTE_NO_BOOT) autotestePinoAPino();
  }

  // Inicializa o Wi-Fi após a estabilização dos servos
  iniciarWifiPadrao();

  ultimaAtividadeUsuario = millis();
  modoAutomatico = false;
  carregarLivroDaFlash();

  if (animacaoContinua == 0) {
    mostrarCelulaAtual();
  }
}

void loop() {
  server.handleClient();
  processarWebSerial();
  processarAnimacaoContinua();

  if (vitrineHabilitada && !modoAutomatico && !modoBolso && animacaoContinua == 0 &&
      (millis() - ultimaAtividadeUsuario >= TEMPO_INATIVIDADE_VITRINE_MS)) {
    ativarModoVitrine();
  }

  if (modoAutomatico && !modoBolso && animacaoContinua == 0 && (millis() - ultimoAvancoAuto >= intervaloAutoMs)) {
    ultimoAvancoAuto = millis();
    ultimaAtividadeUsuario = millis();
    avancarCelula();
  }

  bool b1 = (digitalRead(BTN_ANTERIOR) == LOW);
  bool b2 = (digitalRead(BTN_PAUSE) == LOW);
  bool b3 = (digitalRead(BTN_AVANCAR) == LOW);

  if (!b1 && !b2 && !b3) return;

  delay(30);
  b1 = (digitalRead(BTN_ANTERIOR) == LOW);
  b2 = (digitalRead(BTN_PAUSE) == LOW);
  b3 = (digitalRead(BTN_AVANCAR) == LOW);
  if (!b1 && !b2 && !b3) return;

  ultimaAtividadeUsuario = millis();

  if (animacaoContinua != 0) {
    animacaoContinua = 0;
    repousarTodos(false);
    while (digitalRead(BTN_ANTERIOR) == LOW || digitalRead(BTN_PAUSE) == LOW || digitalRead(BTN_AVANCAR) == LOW) {
      server.handleClient();
      delay(15);
    }
    mostrarCelulaAtual();
    return;
  }

  unsigned long janelaCombo = millis();
  while (millis() - janelaCombo < 400) {
    if (digitalRead(BTN_ANTERIOR) == LOW) b1 = true;
    if (digitalRead(BTN_PAUSE) == LOW)    b2 = true;
    if (digitalRead(BTN_AVANCAR) == LOW)  b3 = true;
    server.handleClient();
    if (b1 && b2 && b3) break;
    delay(10);
  }

  if (b1 && b2 && b3) {
    while (digitalRead(BTN_ANTERIOR) == LOW || digitalRead(BTN_PAUSE) == LOW || digitalRead(BTN_AVANCAR) == LOW) {
      server.handleClient();
      delay(15);
    }
    modoAutomatico = false;
    modoBolso = true;
    labelAtual = "Modo Bolso (Desligado)";
    subLabelAtual = "Servos recolhidos e sem energia";
    repousarTodos(true);
    return;
  }

  if (b1 && b3 && !b2) {
    while (digitalRead(BTN_ANTERIOR) == LOW || digitalRead(BTN_AVANCAR) == LOW) {
      server.handleClient();
      delay(15);
    }
    rodarDadoTatil();
    return;
  }

  if (b1 && !b2 && !b3) {
    unsigned long t0 = millis();
    bool segurou = false;
    while (digitalRead(BTN_ANTERIOR) == LOW) {
      server.handleClient();
      if (!modoAutomatico && !segurou && (millis() - t0 >= 700)) {
        segurou = true;
        voltarInicioPalavra();
      }
      delay(15);
    }
    if (segurou) return;

    if (modoAutomatico) {
      intervaloAutoMs = min(4000UL, intervaloAutoMs + 300);
      feedbackTrocaModo();
    } else {
      int cliques = 1;
      unsigned long janela = millis();
      while (millis() - janela < 350 && cliques < 3) {
        server.handleClient();
        if (digitalRead(BTN_ANTERIOR) == LOW) {
          delay(25);
          while (digitalRead(BTN_ANTERIOR) == LOW) { server.handleClient(); delay(15); }
          cliques++;
          janela = millis();
        }
        delay(10);
      }
      if (cliques == 3) {
        carregarTextoLivre("Equipe LiBraille PROA 2026!");
        feedbackTrocaModo();
        mostrarCelulaAtual();
      } else {
        retrocederCelula();
      }
    }
    return;
  }

  if (b3 && !b1 && !b2) {
    unsigned long t0 = millis();
    bool segurou = false;
    while (digitalRead(BTN_AVANCAR) == LOW) {
      server.handleClient();
      if (!modoAutomatico && !segurou && (millis() - t0 >= 700)) {
        segurou = true;
        pularProximaPalavra();
      }
      delay(15);
    }
    if (segurou) return;

    if (modoAutomatico) {
      intervaloAutoMs = max(500UL, intervaloAutoMs - 300);
      feedbackTrocaModo();
    } else {
      avancarCelula();
    }
    return;
  }

  if (b2 && !b1 && !b3) {
    unsigned long t0 = millis();
    bool apagado = false;
    bool mostrouProgresso = false;

    while (digitalRead(BTN_PAUSE) == LOW) {
      server.handleClient();
      unsigned long tempo = millis() - t0;

      if (!mostrouProgresso && tempo >= 1400) {
        mostrouProgresso = true;
        feedbackBarraProgresso();
        mostrarCelulaAtual();
      }

      if (!apagado && tempo >= 10000) {
        apagado = true;
        apagarLivroSalvo();
      }
      delay(20);
    }

    if (apagado || mostrouProgresso) return;

    unsigned long janelaDuplo = millis();
    bool cliqueDuplo = false;
    while (millis() - janelaDuplo < 380) {
      server.handleClient();
      if (digitalRead(BTN_PAUSE) == LOW) {
        delay(25);
        while (digitalRead(BTN_PAUSE) == LOW) { server.handleClient(); delay(15); }
        cliqueDuplo = true;
        break;
      }
      delay(10);
    }

    if (cliqueDuplo) {
      if (!modoAutomatico && temLivroUsuario) {
        prefs.putUInt("pos", indiceAtual);
        feedbackBookmarkSalvo();
        mostrarCelulaAtual();
      }
    } else {
      modoAutomatico = !modoAutomatico;
      ultimoAvancoAuto = millis();
      feedbackTrocaModo();
      mostrarCelulaAtual();
    }
  }
}