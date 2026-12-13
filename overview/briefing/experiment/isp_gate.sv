// Illustrative ISP start interface, not a vendor IP. 32-bit, single-cycle transfers.
// REV_A accepts START on PWR_OK. Revision B also requires CLK_OK.
module isp_gate (
    input logic clk, rst_n, wr,
    input logic [7:0] offset,
    input logic [31:0] wdata,
    input logic pwr_ok, clk_ok,
    output logic [31:0] rdata,
    output logic active
);
    logic powered;
    wire [1:0] ready = powered ? {clk_ok, pwr_ok} : 2'b00;
`ifdef REV_A
    localparam [1:0] START_MASK = 2'b01;
`else
    localparam [1:0] START_MASK = 2'b11;
`endif

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            powered <= 0;
            active <= 0;
        end else if (wr) begin
            case (offset)
              8'h00: begin
                  powered <= wdata[0];
                  if (!wdata[0]) active <= 0;
              end
              8'h08: if (wdata[0] && ((ready & START_MASK) == START_MASK))
                         active <= 1;
              default: ;
            endcase
        end
    always_comb
        case (offset)
          8'h04: rdata = {30'b0, ready};
          8'h0c: rdata = {31'b0, active};
          default: rdata = 0;
        endcase
endmodule
