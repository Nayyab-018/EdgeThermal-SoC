#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <random>
#include <iomanip>

constexpr int NUM_ZONES = 4;
constexpr double DT = 0.001;
constexpr double T_AMB = 40.0;
constexpr int HORIZON_STEPS = 50;

struct ChipThermalModel {
    // Thermal Capacitance C (J/K)
    double C[NUM_ZONES] = {0.030, 0.040, 0.085, 0.100};

    // High-density mobile SoC + 3D-stacked DRAM thermal resistance (K/W)
    double R_sink[NUM_ZONES] = {11.5, 10.5, 14.5, 16.0};

    // Symmetric Inter-Zone Coupling Resistance R_ij (K/W)
    double R_coup[NUM_ZONES][NUM_ZONES] = {
        {1e9,  5.0,  3.8, 15.0},
        {5.0,  1e9,  3.5, 14.0},
        {3.8,  3.5,  1e9,  2.8},
        {15.0, 14.0, 2.8,  1e9}
    };
};

void generate_workload(int step, std::mt19937& gen, double P_out[NUM_ZONES]) {
    std::normal_distribution<double> noise(0.0, 0.20);

    // Base idle power (Watts)
    P_out[0] = 1.2; P_out[1] = 0.9; P_out[2] = 0.7; P_out[3] = 0.5;

    // Heavy AI NPU + DRAM burst
    if ((step % 450) < 240) {
        P_out[1] += 6.8;
        P_out[2] += 2.5;
        P_out[3] += 1.6;
    }

    // Sustained CPU peak load
    if ((step % 700) > 120 && (step % 700) < 520) {
        P_out[0] += 6.4;
        P_out[2] += 1.4;
    }

    // Heavy Gaming / AI Macro-Burst (pushes junction temp past 85°C)
    if ((step % 2500) > 900 && (step % 2500) < 2200) {
        P_out[0] += 2.8;
        P_out[1] += 3.2;
        P_out[2] += 1.4;
    }

    for (int i = 0; i < NUM_ZONES; ++i) {
        P_out[i] = std::max(0.1, P_out[i] + noise(gen));
    }
}

int main() {
    ChipThermalModel chip;
    std::mt19937 gen(42);
    const int TOTAL_STEPS = 50000;
    std::vector<std::vector<double>> T_hist(TOTAL_STEPS, std::vector<double>(NUM_ZONES, T_AMB));
    std::vector<std::vector<double>> P_hist(TOTAL_STEPS, std::vector<double>(NUM_ZONES, 0.0));

    double T[NUM_ZONES] = {48.0, 46.0, 44.0, 42.0};

    for (int t = 0; t < TOTAL_STEPS; ++t) {
        double P[NUM_ZONES];
        generate_workload(t, gen, P);
        for (int i = 0; i < NUM_ZONES; ++i) {
            T_hist[t][i] = T[i];
            P_hist[t][i] = P[i];
        }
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

    std::ofstream file("telemetry_dataset.csv");
    file << "step,T_cpu,T_npu,T_dram0,T_dram1,"
         << "dT_cpu,dT_npu,dT_dram0,dT_dram1,"
         << "P_cpu,P_npu,P_dram0,P_dram1,"
         << "T_future_cpu,T_future_npu,T_future_dram0,T_future_dram1\n";

    file << std::fixed << std::setprecision(4);
    for (int t = 1; t < TOTAL_STEPS - HORIZON_STEPS; ++t) {
        file << t << ",";
        for (int i = 0; i < NUM_ZONES; ++i) file << T_hist[t][i] << ",";
        for (int i = 0; i < NUM_ZONES; ++i) file << (T_hist[t][i] - T_hist[t-1][i]) / DT << ",";
        for (int i = 0; i < NUM_ZONES; ++i) file << P_hist[t][i] << ",";
        for (int i = 0; i < NUM_ZONES; ++i) {
            file << T_hist[t + HORIZON_STEPS][i] << (i == NUM_ZONES - 1 ? "\n" : ",");
        }
    }
    file.close();
    std::cout << "[SUCCESS] Tuned thermal stress dataset generated.\n";
    return 0;
}
