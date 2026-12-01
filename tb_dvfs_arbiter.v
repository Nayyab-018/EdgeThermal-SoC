`timescale 1ns/1ps

module tb_dvfs_arbiter;
    reg        clk;
    reg        rst_n;
    reg  [7:0] pred_temp_c;
    reg  [7:0] sensor_temp_c;
    wire [1:0] p_state;
    wire [7:0] clk_div_ratio;
    wire [3:0] voltage_vid;
    wire       dram_refresh_2x;
    wire       thermal_alert;

    dvfs_arbiter dut (
        .clk(clk),
        .rst_n(rst_n),
        .pred_temp_c(pred_temp_c),
        .sensor_temp_c(sensor_temp_c),
        .p_state(p_state),
        .clk_div_ratio(clk_div_ratio),
        .voltage_vid(voltage_vid),
        .dram_refresh_2x(dram_refresh_2x),
        .thermal_alert(thermal_alert)
    );

    // 100 MHz System Clock (10 ns period)
    always #5 clk = ~clk;

    integer csv_file;
    integer cycle;

    initial begin
        $dumpfile("dvfs_waves.vcd");
        $dumpvars(0, tb_dvfs_arbiter);
        csv_file = $fopen("rtl_trace.csv", "w");
        $fwrite(csv_file, "time_ns,pred_temp,sensor_temp,p_state,clk_ratio,vid,dram_ref2x,alert\n");

        clk = 0; rst_n = 0; pred_temp_c = 8'd50; sensor_temp_c = 8'd48;
        #20 rst_n = 1;

        // Sweep realistic thermal ramp-up and cool-down driven by TinyML predictions
        for (cycle = 0; cycle < 45; cycle = cycle + 1) begin
            #10;
            if (cycle < 22) begin
                pred_temp_c   = 8'd68 + cycle;      // TinyML predicts rising hotspot (68 -> 89°C)
                sensor_temp_c = 8'd64 + cycle;      // Physical sensor lags ~4°C behind
            end else begin
                pred_temp_c   = 8'd90 - (cycle - 22); // Cooldown phase
                sensor_temp_c = 8'd86 - (cycle - 22);
            end
            $fwrite(csv_file, "%0t,%0d,%0d,%0d,%0d,%0d,%0d,%0d\n",
                    $time, pred_temp_c, sensor_temp_c, p_state, clk_div_ratio, voltage_vid, dram_refresh_2x, thermal_alert);
        end

        $fclose(csv_file);
        $display("[SUCCESS] Verilog RTL simulation completed -> rtl_trace.csv & dvfs_waves.vcd");
        $finish;
    end
endmodule
