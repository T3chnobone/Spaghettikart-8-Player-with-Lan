import sys, os
d, out = sys.argv[1], sys.argv[2]
names = ["padhub_xbox360","padhub_xbox360_body","padhub_xbox360_q1","padhub_xbox360_q2","padhub_xbox360_q3","padhub_xbox360_q4",
         "padhub_xboxone","padhub_xboxone_body","padhub_ps4","padhub_ps4_body","padhub_ps4_led","padhub_ps5","padhub_ps5_body","padhub_ps5_led"]
with open(out, "w") as f:
    f.write("// Generated from Pad-Hub's assets (github.com/T3chnobone/Pad-Hub) by make_icons.py. Built-in copies of\n// textures/padhub_*.png: a file with the same name in the textures folder is used instead.\n")
    for n in names:
        b = open(f"{d}/{n}.png", "rb").read()
        f.write(f"static const unsigned char k_{n}[{len(b)}] = {{\n")
        for i in range(0, len(b), 24):
            f.write("    " + ",".join(str(x) for x in b[i:i+24]) + ",\n")
        f.write("};\n")
    f.write("struct EmbeddedPng { const char* file; const unsigned char* data; unsigned int size; };\n")
    f.write("static const EmbeddedPng kEmbeddedPngs[] = {\n")
    for n in names:
        f.write(f'    {{ "{n}.png", k_{n}, sizeof(k_{n}) }},\n')
    f.write("};\n")
