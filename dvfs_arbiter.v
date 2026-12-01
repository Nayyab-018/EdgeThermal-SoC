// Synthesizable Hardware DVFS & Thermal Throttling Arbiter (Verilog-2001)
// Interfaces with TinyML Thermal Predictor bus (8-bit unsigned °C)

module dvfs_arbiter (
    input  wire       clk,
    input  wire       rst_n,
    input  wire [7:0] pred_temp_c,     // 50ms ahead predicted temp from TinyML core
    input  wire [7:0] sensor_temp_c,   // Instantaneous on-die diode temp
    output reg  [1:0] p_state,         // 00: P0(100%), 01: P1(88%), 10: P2(72%), 11: P3(50%)
    output reg  [7:0] clk_div_ratio,   // Clock frequency percentage (50 to 100)
    output reg  [3:0] voltage_vid,     // PMIC Voltage ID code (mV step)
    output reg        dram_refresh_2x, // Doubles DRAM refresh rate above 80°C (JEDEC spec)
    output reg        thermal_alert    // Hardware interrupt flag
);

    // P-State Encodings
    localparam P0_TURBO = 2'b00; // 100% freq, 1.05V (VID 4'hF)
    localparam P1_TRIM  = 2'b01; //  88% freq, 0.95V (VID 4'hC)
    localparam P2_BAL   = 2'b10; //  72% freq, 0.85V (VID 4'h9)
    localparam P3_ECO   = 2'b11; //  50% freq, 0.75V (VID 4'h5)

    // Effective worst-case temperature (max of predicted & actual sensor)
    wire [7:0] eff_temp = (pred_temp_c > sensor_temp_c) ? pred_temp_c : sensor_temp_c;

    // Synchronous FSM with 2°C Hysteresis to Prevent Clock Chatter
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            p_state         <= P0_TURBO;
            clk_div_ratio   <= 8'd100;
            voltage_vid     <= 4'hF;
            dram_refresh_2x <= 1'b0;
            thermal_alert   <= 1'b0;
        end else begin
            // JEDEC LPDDR5/HBM Rule: Double refresh rate when DRAM/SoC >= 80°C
            dram_refresh_2x <= (eff_temp >= 8'd80) ? 1'b1 : 1'b0;
            thermal_alert   <= (eff_temp >= 8'd85) ? 1'b1 : 1'b0;

            case (p_state)
                P0_TURBO: begin
                    if (eff_temp >= 8'd85)      p_state <= P3_ECO;
                    else if (eff_temp >= 8'd82) p_state <= P2_BAL;
                    else if (eff_temp >= 8'd79) p_state <= P1_TRIM;
                end

                P1_TRIM: begin
                    if (eff_temp >= 8'd85)      p_state <= P3_ECO;
                    else if (eff_temp >= 8'd82) p_state <= P2_BAL;
                    else if (eff_temp <= 8'd76) p_state <= P0_TURBO; // 3°C hysteresis
                end

                P2_BAL: begin
                    if (eff_temp >= 8'd85)      p_state <= P3_ECO;
                    else if (eff_temp <= 8'd79) p_state <= P1_TRIM;  // 3°C hysteresis
                end

                P3_ECO: begin
                    if (eff_temp <= 8'd82)      p_state <= P2_BAL;   // 3°C hysteresis
                end
            endcase

            // Output Decode Logic
            case (p_state)
                P0_TURBO: begin clk_div_ratio <= 8'd100; voltage_vid <= 4'hF; end
                P1_TRIM:  begin clk_div_ratio <= 8'd88;  voltage_vid <= 4'hC; end
                P2_BAL:   begin clk_div_ratio <= 8'd72;  voltage_vid <= 4'h9; end
                P3_ECO:   begin clk_div_ratio <= 8'd50;  voltage_vid <= 4'h5; end
            endcase
        end
    end
endmodule
