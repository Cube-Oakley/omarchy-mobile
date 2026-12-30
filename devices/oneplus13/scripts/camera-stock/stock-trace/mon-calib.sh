#!/system/bin/sh
# Tag monitor calibration: drop tags that change in plain preview.
cd /data/local/tmp
cp tags-all.txt quiet.txt; : > noisy.txt
r=0
while [ $r -lt 25 ]; do
    r=$((r + 1))
    tr '\n' ',' < quiet.txt | sed 's/,$//' > tags.csv
    dumpsys media.camera -m "$(cat tags.csv)" > /dev/null 2>&1
    sleep 3
    dumpsys media.camera > monr.txt 2>&1
    grep -oE "^ +f[0-9]+:[0-9]+ns: +(REQ|RES):[^:]+" monr.txt | sed -E 's/.*(REQ|RES)://' | sort -u > new.txt
    grep -vxF -f noisy.txt new.txt > fresh.txt
    echo "round $r: $(grep -cE '^ +f[0-9]+:' monr.txt) events, $(wc -l < fresh.txt) new: $(tr '\n' ' ' < fresh.txt)"
    [ -s fresh.txt ] || break
    cat fresh.txt >> noisy.txt
    grep -vxF -f noisy.txt tags-all.txt > quiet.txt
done
tr '\n' ',' < quiet.txt | sed 's/,$//' > tags.csv
echo "quiet $(wc -l < quiet.txt), noisy $(wc -l < noisy.txt)"
