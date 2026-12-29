// [Projeto N] Ritmo dos quadros e som, para o UN5 e para o Heroes 3: cada quadro sai na hora certa do relogio (e nao quando
// a placa de som pede), acompanhando a tela quando ela e de 60 Hz (ou multiplo). O som se estica ate 0,5% para acompanhar.
#pragma once

#include <SDL.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace pn_ritmo {

void set_window(SDL_Window *window);  // thread da janela, de tempos em tempos: monitor e taxa da tela
int refresh();                         // Hz do monitor onde a janela esta; 0 = ainda nao sei
void sleep_until(std::uint64_t counter, bool (*stop)());

class Clock {
public:
    explicit Clock(const char *name) : name_(name) {}
    void wait(double hz, bool lock_to_display, bool (*stop)());  // espera a hora do proximo quadro
    void reset() { next_ = 0; }                                   // depois de uma pausa
    void report();                                                // resumo no log
private:
    void note(double late_ms);
    const char *name_;
    std::uint64_t next_ = 0, last_ = 0, log_at_ = 0;
    std::vector<float> times_;
    unsigned late_ = 0, reports_ = 0;
    std::mutex mutex_;  // o resumo final sai da thread da janela
    double worst_ = 0.0;
    void blame(double ms, bool late);  // de onde veio o atraso
    std::uint64_t seen_us_[9] = {};
    double seen_wait_[3] = {};
    std::uint32_t seen_tasks_ = 0;
    unsigned shown_ = 0;
    unsigned blames_[12] = {};
    double costs_[12] = {};
};

// Fila de som com o tamanho certo: entra mais ou menos rapido do que toca, sem estalo e sem atraso acumulado.
class Feed {
public:
    void push(SDL_AudioDeviceID device, const std::int16_t *stereo, std::size_t frames, int rate);
    void reset() { level_ = -1.0; }
private:
    double pos_ = 0.0, level_ = -1.0;
    std::int16_t tail_[8] = {};  // os 4 ultimos pares do bloco anterior
    std::vector<std::int16_t> in_, out_;
};

}  // namespace pn_ritmo
