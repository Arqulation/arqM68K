# The synthesis window of MPEG audio layers I and II (ISO/IEC 11172-3, table 3-B.3) as whole numbers of
# 65536ths: the first 257, and the rest by its symmetry. Checks that it is smooth, to catch a wrong digit.
half = [
0,-1,-1,-1,-1,-1,-1,-2,-2,-2,-2,-3,-3,-4,-4,-5,-5,-6,-7,-7,-8,-9,-10,-11,-13,-14,-16,-17,-19,-21,-24,-26,
-29,-31,-35,-38,-41,-45,-49,-53,-58,-63,-68,-73,-79,-85,-91,-97,-104,-111,-117,-125,-132,-139,-146,-154,-161,-169,-176,-183,-190,-196,-202,-208,
213,218,222,225,227,228,228,227,224,221,215,208,200,189,177,163,146,127,106,83,57,29,-2,-36,-72,-111,-153,-197,-244,-294,-347,-401,
-459,-519,-581,-645,-711,-779,-848,-919,-991,-1064,-1137,-1210,-1283,-1356,-1428,-1498,-1567,-1634,-1698,-1759,-1817,-1870,-1919,-1962,-2001,-2032,-2057,-2075,-2085,-2087,-2080,-2063,
2037,2000,1952,1893,1822,1739,1644,1535,1414,1280,1131,970,794,605,402,185,-45,-288,-545,-814,-1095,-1388,-1692,-2006,-2330,-2663,-3004,-3351,-3705,-4063,-4425,-4788,
-5153,-5517,-5879,-6237,-6589,-6935,-7271,-7597,-7910,-8209,-8491,-8755,-8998,-9219,-9416,-9585,-9727,-9838,-9916,-9959,-9966,-9935,-9863,-9750,-9592,-9389,-9139,-8840,-8492,-8092,-7640,-7134,
6574,5959,5288,4561,3776,2935,2037,1082,70,-998,-2122,-3300,-4533,-5818,-7154,-8540,-9975,-11455,-12980,-14548,-16155,-17799,-19478,-21189,-22929,-24694,-26482,-28289,-30112,-31947,-33791,-35640,
-37489,-39336,-41176,-43006,-44821,-46617,-48390,-50137,-51853,-53534,-55178,-56778,-58333,-59838,-61289,-62684,-64019,-65290,-66494,-67629,-68692,-69679,-70590,-71420,-72169,-72835,-73415,-73908,-74313,-74630,-74856,-74992,
75038]
assert len(half) == 257, len(half)
window = half + [0] * 255
for i in range(257, 512):
    window[i] = window[512 - i] if i % 64 == 0 else -window[512 - i]
# The window without its blocks' turned signs is smooth: no second difference stands out from its neighbours
smooth = [w * (-1 if (i // 64) & 1 else 1) for i, w in enumerate(window)]
worst = []
for i in range(2, 510):
    second = smooth[i + 1] - 2 * smooth[i] + smooth[i - 1]
    around = [smooth[j + 1] - 2 * smooth[j] + smooth[j - 1] for j in (i - 1, i + 1)]
    worst.append((abs(second - sum(around) / 2), i))
worst.sort(reverse=True)
print('least smooth places:', worst[:6])
print('sum', sum(smooth), 'sum of window', sum(window))
if __name__ == '__main__':
    import math, sys
    if len(sys.argv) > 1:
        out = ['// Made by tools/mpegwindow.py.', '', '// The synthesis window (ISO/IEC 11172-3, table 3-B.3), times 65536', 'static const int32_t mpegWindow[512] = {']
        out += ['\t' + ' '.join('%d,' % v for v in window[n:n + 16]) for n in range(0, 512, 16)]
        out += ['};', '', '// cos(n * pi / 64) times 32768, for n from 0 to 127', 'static const int32_t mpegCosine[128] = {']
        cosines = [round(math.cos(n * math.pi / 64) * 32768) for n in range(128)]
        out += ['\t' + ' '.join('%d,' % v for v in cosines[n:n + 16]) for n in range(0, 128, 16)]
        out += ['};', '', '// The scalefactors, 2 to the power 1 - n / 3, times 268435456', 'static const int32_t mpegScale[64] = {']
        scales = [round(2 ** (1 - n / 3) * 268435456) for n in range(63)] + [0]
        out += ['\t' + ' '.join('%d,' % v for v in scales[n:n + 8]) for n in range(0, 64, 8)]
        out += ['};', '']
        open(sys.argv[1], 'w', newline='\n').write('\n'.join(out))
