package a;
    typedef logic [7:0] byte_t;
    localparam int W = 4;
    localparam byte_t Mask = 8'hA5;
    typedef enum logic {Disabled, Enabled} state_t;
endpackage

package b;
    localparam int W = 2;
    localparam logic [7:0] Mask = 8'h11;
endpackage

package helper;
    localparam logic [7:0] Mask = 8'h42;
    function automatic logic [7:0] g(input logic [7:0] v);
        return v ^ Mask;
    endfunction
endpackage

package import_functions_pkg;
    import a::byte_t;
    typedef byte_t payload_t;
    localparam payload_t LocalMask = 8'h61;
    import a::*;
    localparam payload_t PackageMask = Mask ^ LocalMask;

    function automatic payload_t transform(input payload_t value);
        return value ^ Mask ^ LocalMask;
    endfunction

    import b::*;
endpackage

package local_function_pkg;
    import helper::*;
    function automatic logic [7:0] f(input logic [7:0] v);
        return g(v);
    endfunction
    function automatic logic [7:0] g(input logic [7:0] v);
        return v ^ 8'h73;
    endfunction
endpackage

package local_mask_pkg;
    import a::*;
    localparam logic [7:0] Mask = 8'hFF;
    function automatic logic [7:0] f(input logic [7:0] v);
        return v ^ Mask;
    endfunction
endpackage

package imported_pkg;
    typedef enum logic {
        Disabled,
        Enabled
    } state_t;
endpackage

package importing_pkg;
    import imported_pkg::*;
endpackage

package typedef_import_pkg;
    import a::state_t;
    typedef state_t s_t;
endpackage

package unreferenced_pkg;
    import a::*, b::*;
    localparam int K = 9;
endpackage

package nested_pkg;
    import helper::g;
    localparam logic [7:0] Mask = 8'h21;
    function automatic logic [7:0] f(input logic [7:0] v);
        return g(v) ^ Mask;
    endfunction
endpackage

import b::*;

interface package_import_header_if import a::*; #(parameter int P = W) ();
    logic [W-1:0] member_data;
    logic [P-1:0] param_data;
endinterface

module package_import_function_ok import a::W; (
    input logic clk,
    input logic rst_n,
    input logic [7:0] d,
    output logic [7:0] q_transform, q_package_mask, q_local_function,
                       q_local_mask, q_nested, q_unreferenced, q_iface_member, q_iface_param,
    output logic q_enum,
    output logic [W-1:0] q_module_header
);
    localparam logic [7:0] Mask = 8'hCC;
    typedef_import_pkg::s_t state;
    assign state = d[0] ? a::Enabled : a::Disabled;

    package_import_header_if bus();
    assign bus.member_data = d[3:0];
    assign bus.param_data = d[7:4];

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            q_transform <= '0;
            q_package_mask <= '0;
            q_local_function <= '0;
            q_local_mask <= '0;
            q_enum <= '0;
        end else begin
            q_transform <= import_functions_pkg::transform(d) ^ Mask;
            q_package_mask <= d ^ import_functions_pkg::PackageMask;
            q_local_function <= local_function_pkg::f(d);
            q_local_mask <= local_mask_pkg::f(d);
            q_enum <= state == a::Enabled;
        end
    end

    always_ff @(posedge clk) begin
        q_nested <= nested_pkg::f(d);
        q_unreferenced <= d ^ 8'(unreferenced_pkg::K);
        q_iface_member <= {4'b0, bus.member_data};
        q_iface_param <= {4'b0, bus.param_data};
        q_module_header <= d[3:0];
    end
endmodule
