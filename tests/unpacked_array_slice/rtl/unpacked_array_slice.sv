typedef struct packed { logic [2:0] a; logic [2:0] b; logic [1:0] c; } w_t;
typedef struct packed { w_t h; logic [7:0] l; } n_t;
typedef struct { logic [7:0] m [3:0]; } st_t;
module unpacked_array_slice (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [31:0] d,
    output logic [127:0] q,
    output logic [127:0] plain_q
);
    logic [127:0] o;
    logic [7:0] mem [4];
    logic [7:0] dst [3:0];
    logic [7:0] cp [2];
    logic [7:0] asc [2:5];
    logic [7:0] nz [7:4];
    w_t sm [4];
    w_t sc [2];
    st_t st;

    always_comb begin
        mem[0] = d[7:0];
        mem[1] = d[15:8];
        mem[2] = d[23:16];
        mem[3] = d[31:24];
        dst[3:2] = mem[0:1];
        dst[1:0] = mem[2:3];
        cp = mem[1+:2];
    end

    // Member of a struct, ascending dimensions and non-zero bases.
    always_comb begin
        st.m[2:1] = dst[1:0];
        st.m[3] = d[7:0];
        st.m[0] = d[15:8];
        asc[2:3] = st.m[3:2];
        asc[4+:2] = st.m[1-:2];
        nz[7-:2] = asc[3:4];
        nz[5:4] = asc[4:5];
    end

    // Slices of struct arrays.
    always_comb begin
        sm[0] = d[7:0];
        sm[1:2] = '{d[15:8], d[23:16]};
        sm[3] = d[31:24];
        sc = sm[2:3];
    end

    logic [7:0] held [4];
    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) begin
            held[1:2] <= '{default: '0};
            held[0] <= '0;
            held[3] <= '0;
        end else begin
            held[1:2] <= mem[2:3];
            if (d[30]) held[0] <= d[23:16];
            held[3] <= d[31:24];
        end

    assign o[63:0] = {dst[3], dst[2], dst[1], dst[0], cp[1], cp[0], st.m[2], st.m[1]};
    assign o[127:64] = {asc[2], asc[3], asc[4], asc[5], nz[7], nz[6], nz[5], nz[4]}
                     ^ 64'({sc[1], sc[0], sm[1], held[3], held[2], held[1], held[0]});

    always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= '0;
        else q <= o;

    always_ff @(posedge clk) plain_q <= o;
endmodule
