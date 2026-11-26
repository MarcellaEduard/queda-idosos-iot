// ============================================================
// Logica de deteccao de queda (sem dependencias de hardware).
// Pode ser compilada no PC (g++) para testes: tools/teste_deteccao.cpp
// ============================================================
#pragma once
#include <math.h>

// Parametros de deteccao
const float         LIMIAR_QUEDA_LIVRE  = 0.5f;  // g   : SVM abaixo disso = queda livre
const float         LIMIAR_IMPACTO      = 1.5f;  // g   : SVM acima disso = impacto
const unsigned long DURACAO_QUEDA_MIN   = 100;   // ms  : tempo minimo de queda livre
const unsigned long JANELA_IMPACTO      = 500;   // ms  : tempo maximo ate o impacto
const float         LIMIAR_INCLINACAO   = 0.5f;  // |cos(theta)| < 0.5 => angulo > 60 graus
const unsigned long DURACAO_INCLINACAO  = 200;   // ms  : inclinacao sustentada

enum ResultadoDeteccao { NENHUM = 0, QUEDA_IMPACTO = 1, QUEDA_INCLINACAO = 2 };

class DetectorQueda {
 public:
  // Chamar a cada amostra. Retorna o tipo de queda detectada (ou NENHUM).
  ResultadoDeteccao atualizar(float ax, float ay, float az, unsigned long agora) {
    float svm = sqrtf(ax * ax + ay * ay + az * az);
    svmMax_ = svm > svmMax_ ? svm : svmMax_;

    // ---- Metodo 1: queda livre seguida de impacto ----
    switch (fase_) {
      case LIVRE_OCIOSO:
        if (svm < LIMIAR_QUEDA_LIVRE) { fase_ = EM_QUEDA_LIVRE; inicio_ = agora; svmMax_ = svm; }
        break;
      case EM_QUEDA_LIVRE:
        if (svm >= LIMIAR_QUEDA_LIVRE) {
          if (agora - inicio_ >= DURACAO_QUEDA_MIN) { fase_ = AGUARDA_IMPACTO; inicio_ = agora; svmMax_ = svm; }
          else fase_ = LIVRE_OCIOSO;  // queda livre curta demais: descarta
        }
        break;
      case AGUARDA_IMPACTO:
        if (svm >= LIMIAR_IMPACTO) { fase_ = LIVRE_OCIOSO; return QUEDA_IMPACTO; }
        if (agora - inicio_ > JANELA_IMPACTO) fase_ = LIVRE_OCIOSO;
        break;
    }

    // ---- Metodo 2: inclinacao sustentada (usado na demonstracao do Wokwi) ----
    float cosTheta = (svm > 0.5f) ? (az / svm) : 1.0f;
    if (fabsf(cosTheta) < LIMIAR_INCLINACAO) {
      if (!inclinado_) { inclinado_ = true; inicioIncl_ = agora; }
      else if (agora - inicioIncl_ >= DURACAO_INCLINACAO) { inclinado_ = false; return QUEDA_INCLINACAO; }
    } else {
      inclinado_ = false;
    }
    return NENHUM;
  }

  float svmMax() const { return svmMax_; }
  void reiniciar() { fase_ = LIVRE_OCIOSO; inclinado_ = false; }

 private:
  enum Fase { LIVRE_OCIOSO, EM_QUEDA_LIVRE, AGUARDA_IMPACTO };
  Fase fase_ = LIVRE_OCIOSO;
  unsigned long inicio_ = 0, inicioIncl_ = 0;
  bool inclinado_ = false;
  float svmMax_ = 0;
};
