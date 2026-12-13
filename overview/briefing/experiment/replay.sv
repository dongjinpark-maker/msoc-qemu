// Offline replay. Input columns: write flag, byte offset, data for writes only.
// No QEMU read results enter this simulator. Compare them only after simulation.
module tb;
    logic clk=0, rst_n=0, wr, active;
    logic [7:0] offset;
    logic [31:0] wdata, rdata;
    integer file, rc, slot=0, arrives;
    wire pwr_ok = (slot >= 1);
    wire clk_ok = (slot >= arrives);
    isp_gate dut(.*);
    initial begin
        if (!$value$plusargs("clk_slot=%d",arrives)) $fatal(1,"missing stimulus");
        file=$fopen("accesses.txt","r");
        if (!file) $fatal(1,"no stimulus file");
        #1 clk=1; #1 clk=0; rst_n=1;
        while (!$feof(file)) begin
            rc=$fscanf(file,"%d %h %h\n",wr,offset,wdata);
            if (rc==3) begin
                #1;
                if (!wr) $display("READ %0d %08x",slot,rdata);
                clk=1; #1 clk=0;
                slot=slot+1;
            end else if (rc!=-1) $fatal(1,"invalid stimulus");
        end
        $display("ACTIVE %0d",active);
        $fclose(file);
    end
endmodule
