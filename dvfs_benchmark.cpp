#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <random>
#include <chrono>
#include <algorithm>
#include <iomanip>
#include "tinyml_weights.h"

constexpr int NUM_ZONES = 4;
constexpr double DT = 0.001;
constexpr double T_AMB = 40.0;
constexpr double T_LIMIT = 85.0;

struct ChipThermalModel {
    double C[NUM_ZONES] = {0.030, 0.040, 0.085, 0.100};
    double R_sink[NUM_ZONES] = {11.5, 10.5, 14.5, 16.0};
    double R_coup[NUM_ZONES][NUM_ZONES] = {
        {1e9,  5.0,  3.8, 15.0},
        {5.0,  1e9,  3.5, 14.0},
        {3.8,  3.5,  1e9,  2.8},
        {15.0, 14.0, 2.8,  1e9}
    };
};

// Zero-dependency TinyML forward pass (12 -> 24 -> 12 -> 4)
void tinyml_predict(const float raw_in[12], float pred_out[4]) {
    float x[12];
    for (int i = 0; i < 12; ++i) {
        x[i] = (raw_in[i] - IN_MEAN[i]) / IN_STD[i];
    }

    float h1[24];
    for (int i = 0; i < 24; ++i) {
        float sum = B1[i];
        for (int j = 0; j < 12; ++j) sum += W1[i][j] * x[j];
        h1[i] = (sum > 0.0f) ? sum : 0.0f; // ReLU
    }

    float h2[12];
    for (int i = 0; i < 12; ++i) {
        float sum = B2[i];
        for (int j = 0; j < 24; ++j) sum += W2[i][j] * h1[j];
        h2[i] = (sum > 0.0f) ? sum : 0.0f; // ReLU
    }

    for (int i = 0; i < 4; ++i) {
        float sum = B3[i];
        for (int j = 0; j < 12; ++j) sum += W3[i][j] * h2[j];
        pred_out[i] = sum;
    }
}

void get_demand_power(int step, std::mt19937& gen, double P_req[NUM_ZONES]) {
    std::normal_distribution<double> noise(0.0, 0.20);
    P_req[0] = 1.2; P_req[1] = 0.9; P_req[2] = 0.7; P_req[3] = 0.5;

    if ((step % 450) < 240) {
        P_req[1] += 6.8; P_req[2] += 2.5; P_req[3] += 1.6;
    }
    if ((step % 700) > 120 && (step % 700) < 520) {
        P_req[0] += 6.4; P_req[2] += 1.4;
    }
    if ((step % 2500) > 900 && (step % 2500) < 2200) {
        P_req[0] += 2.8; P_req[1] += 3.2; P_req[2] += 1.4;
    }
    for (int i = 0; i < NUM_ZONES; ++i) {
        P_req[i] = std::max(0.1, P_req[i] + noise(gen));
    }
}

void step_physics(const ChipThermalModel& chip, double T[NUM_ZONES], const double P[NUM_ZONES]) {
    double dT[NUM_ZONES] = {0.0};
    for (int i = 0; i < NUM_ZONES; ++i) {
        double q_sink = (T[i] - T_AMB) / chip.R_sink[i];
        double q_coup = 0.0;
        for (int j = 0; j < NUM_ZONES; ++j) {
            if (i != j) q_coup += (T[i] - T[j]) / chip.R_coup[i][j];
        }
        dT[i] = (P[i] - q_sink - q_coup) / chip.C[i];
    }
    for (int i = 0; i < NUM_ZONES; ++i) T[i] += dT[i] * DT;
}

int main() {
    ChipThermalModel chip;
    std::mt19937 gen(101); // Fresh unseen random seed
    const int SIM_STEPS = 10000; // 10 seconds closed-loop evaluation

    double T_react[NUM_ZONES] = {48.0, 46.0, 44.0, 42.0};
    double T_ai[NUM_ZONES]    = {48.0, 46.0, 44.0, 42.0};
    double T_ai_prev[NUM_ZONES] = {48.0, 46.0, 44.0, 42.0};

    double sum_perf_react = 0.0, sum_perf_ai = 0.0;
    int violations_react = 0, violations_ai = 0;
    double max_T_react = 0.0, max_T_ai = 0.0;
    double total_infer_us = 0.0;

    std::ofstream out("closed_loop_results.csv");
    out << "step,maxT_react,maxT_ai,dramT_react,dramT_ai,freq_react,freq_ai,pstate_ai\n";
    out << std::fixed << std::setprecision(4);

    for (int t = 0; t < SIM_STEPS; ++t) {
        double P_req[NUM_ZONES];
        get_demand_power(t, gen, P_req);

        // --- 1. REACTIVE BASELINE CONTROLLER ---
        double cur_max_react = *std::max_element(T_react, T_react + NUM_ZONES);
        double freq_react = (cur_max_react >= T_LIMIT) ? 0.45 : 1.00;
        // Dynamic power scales roughly with f^1.6 (DVFS voltage-frequency law)
        double p_scale_react = std::pow(freq_react, 1.6);
        double P_act_react[NUM_ZONES];
        for (int i = 0; i < NUM_ZONES; ++i) P_act_react[i] = P_req[i] * p_scale_react;
        step_physics(chip, T_react, P_act_react);

        cur_max_react = *std::max_element(T_react, T_react + NUM_ZONES);
        if (cur_max_react > T_LIMIT) violations_react++;
        max_T_react = std::max(max_T_react, cur_max_react);
        sum_perf_react += freq_react;

        // --- 2. PROACTIVE TINYML DVFS CONTROLLER ---
        float feats[12];
        for (int i = 0; i < NUM_ZONES; ++i) {
            feats[i]     = static_cast<float>(T_ai[i]);
            feats[i + 4] = static_cast<float>((T_ai[i] - T_ai_prev[i]) / DT);
            feats[i + 8] = static_cast<float>(P_req[i]);
        }

        float pred_T[4];
        auto t0 = std::chrono::high_resolution_clock::now();
        tinyml_predict(feats, pred_T);
        auto t1 = std::chrono::high_resolution_clock::now();
        total_infer_us += std::chrono::duration<double, std::micro>(t1 - t0).count();

        float pred_max = *std::max_element(pred_T, pred_T + NUM_ZONES);
        double cur_max_ai = *std::max_element(T_ai, T_ai + NUM_ZONES);
        double peak_est = std::max(static_cast<double>(pred_max), cur_max_ai);

        // 4-Level Hardware P-State Selection
        int pstate = 0;
        double freq_ai = 1.00; // P0: Turbo 100%
        if (peak_est >= 84.5) {
            pstate = 3; freq_ai = 0.50; // P3: Emergency Eco 50%
        } else if (peak_est >= 82.0) {
            pstate = 2; freq_ai = 0.72; // P2: Balanced 72%
        } else if (peak_est >= 78.5) {
            pstate = 1; freq_ai = 0.88; // P1: Proactive Trim 88%
        }

        double p_scale_ai = std::pow(freq_ai, 1.6);
        double P_act_ai[NUM_ZONES];
        for (int i = 0; i < NUM_ZONES; ++i) {
            T_ai_prev[i] = T_ai[i];
            P_act_ai[i] = P_req[i] * p_scale_ai;
        }
        step_physics(chip, T_ai, P_act_ai);

        cur_max_ai = *std::max_element(T_ai, T_ai + NUM_ZONES);
        if (cur_max_ai > T_LIMIT) violations_ai++;
        max_T_ai = std::max(max_T_ai, cur_max_ai);
        sum_perf_ai += freq_ai;

        out << t << "," << cur_max_react << "," << cur_max_ai << ","
            << T_react[2] << "," << T_ai[2] << ","
            << freq_react * 100.0 << "," << freq_ai * 100.0 << "," << pstate << "\n";
    }

    out.close();
    std::cout << "================ CLOSED-LOOP C++ BENCHMARK ================\n";
    std::cout << "TinyML Inference Latency : " << (total_infer_us / SIM_STEPS) << " us/step\n";
    std::cout << "Reactive Peak Temp       : " << max_T_react << " °C | Violations (>85°C): " << violations_react << " ms\n";
    std::cout << "TinyML-DVFS Peak Temp    : " << max_T_ai << " °C | Violations (>85°C): " << violations_ai << " ms\n";
    std::cout << "Reactive Avg Throughput  : " << (sum_perf_react / SIM_STEPS) * 100.0 << " %\n";
    std::cout << "TinyML-DVFS Avg Throughput: " << (sum_perf_ai / SIM_STEPS) * 100.0 << " %\n";
    std::cout << "===========================================================\n";
    return 0;
}
