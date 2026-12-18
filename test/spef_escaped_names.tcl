# read_spef maps escaped SPEF names (divider, brackets, backslash, other) to sta names.
# Escaped bracket net c\[0\] sits beside bus bit c[0], so an unescaped c[0]
# would find the wrong net.
read_liberty asap7_small.lib.gz
read_verilog spef_escaped_names.v
link_design top
read_spef spef_escaped_names.spef
report_parasitic_annotation -report_unannotated
