import sys
# Decode fake_transit_sent.log: frames are 7E 7E type addr len buf[len] 0A 0D (CommandTokens' X#0..X#C = 00..03)
tok = {'X#0':'00','X#A':'01','X#B':'02','X#C':'03'}
b=[int(tok.get(t,t),16) for t in (l.strip() for l in open(sys.argv[1]).read().replace('\r','').split('\n')) if t]
i=0; out=[]
while i+4 < len(b):
    if b[i]!=0x7E or b[i+1]!=0x7E: out.append(f"?? stray byte {b[i]:02X}"); i+=1; continue
    typ, addr, ln = b[i+2], b[i+3], b[i+4]
    buf=b[i+5:i+5+ln]; tail=b[i+5+ln:i+7+ln]
    ok = tail==[0x0A,0x0D]
    if typ==2 and ln==5:
        out.append(f"unit {addr:2d} SIGNAL mode {buf[0]:02X} freq {buf[1]<<8|buf[2]} bw {buf[3]:02X} pw {buf[4]:02X}{'' if ok else ' BAD-END'}")
    elif typ==1:
        out.append(f"unit {addr:2d} OUTPUT {'ON' if buf and buf[0] else 'OFF'}{'' if ok else ' BAD-END'}")
    else:
        out.append(f"unit {addr:2d} type {typ:02X} buf {' '.join('%02X'%x for x in buf)}")
    i += 7+ln
print("\n".join(out))
