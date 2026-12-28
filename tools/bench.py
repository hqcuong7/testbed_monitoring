"""Thu frame tu ESP32-C6 qua UART, dong thoi gui/nhan UDP voi ESP. Python 3.10+, can pyserial.

Chay:   python tools/bench.py --port COM16 --out run1
Dung:   Ctrl+C -> xuat frames.pcap, frames.csv va thong ke do tre hook.
Offline: python tools/bench.py --from-log run1/serial_raw.log --out run1_again
"""
import argparse
import csv
import socket
import struct
import threading
from collections import Counter
from pathlib import Path

PC_PORT = 5000    # ESP gui toi cong nay tren laptop
ESP_PORT = 5001   # laptop gui toi cong nay tren ESP
GAP_S = 0.1
SRC = {0: 'tx', 1: 'tx_by_ref', 2: 'rx'}


def udp_receiver(stop):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(('0.0.0.0', PC_PORT))
        s.settimeout(0.2)
        while not stop.is_set():
            try:
                s.recvfrom(2048)
            except socket.timeout:
                pass


def udp_sender(stop, state, gap_s):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        seq = 0
        while not stop.is_set():
            if state.get('ip'):
                s.sendto(struct.pack('<I', seq) + bytes(124), (state['ip'], ESP_PORT))
                seq += 1
            stop.wait(gap_s)



def collect(args):
    import serial

    log = args.out / 'serial_raw.log'
    state = {'ip': args.esp_ip}
    stop = threading.Event()

    stats = Counter()
    last_drops = None
    preview = []

    for target, a in (
        (udp_receiver, (stop,)),
        (udp_sender, (stop, state, args.gap))
    ):
        threading.Thread(
            target=target,
            args=a,
            daemon=True
        ).start()

    print(f'Dang thu UART: {args.port} @ {args.baud}')
    print('Reset ESP sau khi COM da duoc mo.')
    print('Nhan Ctrl+C de ket thuc.')

    try:
        with serial.Serial(
            args.port,
            args.baud,
            timeout=0.2
        ) as ser, log.open('wb') as raw:

            print(f'Da mo COM: {ser.port} @ {ser.baudrate}')

            while True:
                line = ser.readline()

                if not line:
                    continue

                stats['bytes'] += len(line)
                stats['lines'] += 1

                # Luu nguyen ban du lieu UART
                raw.write(line)
                raw.flush()

                # Luu mot so dong dau de debug
                if len(preview) < 8:
                    preview.append(
                        line.decode(errors='replace').rstrip()
                    )

                if line.startswith(b'@BEGIN,'):
                    stats['begin'] += 1

                elif line.startswith(b'@F,'):
                    stats['frames'] += 1

                elif line.startswith(b'@STAT,'):
                    stats['stat'] += 1

                    fields = line.decode(
                        errors='replace'
                    ).strip().split(',')

                    if len(fields) >= 3:
                        try:
                            last_drops = int(fields[2])
                        except ValueError:
                            pass

                    if len(fields) >= 4 and fields[3] and fields[3] != '-':
                        state['ip'] = fields[3]

                elif line.startswith(b'@ERR'):
                    stats['err'] += 1

                elif line.startswith(b'@WARN'):
                    stats['warn'] += 1

                elif line.startswith(b'@CYCTEST'):
                    stats['cyctest'] += 1

    except KeyboardInterrupt:
        print('\nDung thu, dang xuat file.')

    finally:
        stop.set()

    print('\n========== UART DEBUG ==========')
    print(f'Tong byte nhan : {stats["bytes"]}')
    print(f'Tong dong nhan : {stats["lines"]}')
    print(f'@BEGIN         : {stats["begin"]}')
    print(f'@CYCTEST       : {stats["cyctest"]}')
    print(f'@F             : {stats["frames"]}')
    print(f'@STAT          : {stats["stat"]}')
    print(f'Ring drops     : {last_drops}')
    print(f'@ERR           : {stats["err"]}')
    print(f'@WARN          : {stats["warn"]}')

    print('\nCac dong dau tien:')
    for item in preview:
        print(item[:200])

    print(f'\nRaw log: {log.resolve()}')

    return log


def describe(f):
    """Tra ve (ten giao thuc, nguon, dich) tu frame Ethernet."""
    if len(f) < 14:
        return 'short', '', ''
    et = int.from_bytes(f[12:14], 'big')
    if et == 0x0806 and len(f) >= 42:
        return 'ARP', socket.inet_ntoa(f[28:32]), socket.inet_ntoa(f[38:42])
    if et == 0x0800 and len(f) >= 34:
        ihl = (f[14] & 15) * 4
        proto = f[23]
        src, dst = socket.inet_ntoa(f[26:30]), socket.inet_ntoa(f[30:34])
        if proto in (6, 17) and len(f) >= 14 + ihl + 4:
            sp, dp = struct.unpack('!HH', f[14 + ihl:18 + ihl])
            src, dst = f'{src}:{sp}', f'{dst}:{dp}'
        return {1: 'ICMP', 6: 'TCP', 17: 'UDP'}.get(proto, f'IP{proto}'), src, dst
    return {0x888e: 'EAPOL', 0x86dd: 'IPv6'}.get(et, f'0x{et:04x}'), '', ''


def export(log, out):
    mhz, drops, stat_count, skipped, rows = 160, None, 0, 0, []
    for no, line in enumerate(log.read_text(errors='replace').splitlines(), 1):
        if line.startswith('@BEGIN,'):
            try:
                mhz = int(line.split(',')[1])
            except (IndexError, ValueError):
                pass
        elif line.startswith('@STAT,'):
            parts = line.split(',')
            if len(parts) >= 3:
                try:
                    drops = int(parts[2])
                    stat_count += 1
                except ValueError:
                    pass
        elif line.startswith('@F,'):
            try:
                parts = line.split(',')
                if len(parts) == 9:
                    _, n, src, t_us, c0_s, c1_s, orig, cap, hx = parts
                    c0, c1 = int(c0_s), int(c1_s)
                    cyc = (c1 - c0) & 0xFFFFFFFF
                elif len(parts) == 8:
                    # Tuong thich nguoc voi log cu chi gui hook_cycles
                    _, n, src, t_us, cyc_s, orig, cap, hx = parts
                    c0, c1 = '', ''
                    cyc = int(cyc_s)
                else:
                    raise ValueError(f'so truong @F khong hop le ({len(parts)})')
                frame = bytes.fromhex(hx)
                if len(frame) != int(cap):
                    raise ValueError('cap_len khong khop')
                proto, s, d = describe(frame)
                rows.append(dict(
                    n=int(n), source=SRC[int(src)], dir='RX' if int(src) == 2 else 'TX',
                    t_us=int(t_us), c0=c0, c1=c1, hook_cycles=cyc,
                    hook_ns=round(cyc * 1000 / mhz),
                    orig_len=int(orig), cap_len=int(cap), proto=proto, src=s, dst=d,
                    dst_mac=frame[:6].hex(':'), src_mac=frame[6:12].hex(':'), frame=frame))
            except (ValueError, KeyError) as exc:
                skipped += 1
                print(f'Bo qua dong {no}: {exc}')
    if not rows:
        raise ValueError('Khong co frame nao trong log.')

    # Kiem tra tinh lien tuc cua chi so ring n truoc khi sap xep theo t_us
    first_n, last_n = rows[0]['n'], rows[-1]['n']
    n_gaps = []
    n_resets = 0
    for prev, curr in zip(rows, rows[1:]):
        diff = curr['n'] - prev['n']
        if diff > 1:
            n_gaps.append((prev['n'], curr['n'], diff - 1))
        elif diff <= 0:
            n_resets += 1

    rows.sort(key=lambda r: r['t_us'])

    with (out / 'frames.pcap').open('wb') as pcap:
        pcap.write(struct.pack('<IHHiIII', 0xa1b2c3d4, 2, 4, 0, 0, 65535, 1))  # Ethernet
        for r in rows:  # timestamp la uptime cua MCU, khong phai gio that
            sec, usec = divmod(r['t_us'], 1_000_000)
            pcap.write(struct.pack('<IIII', sec, usec, r['cap_len'], r['orig_len']) + r['frame'])

    cols = [k for k in rows[0] if k != 'frame']
    with (out / 'frames.csv').open('w', newline='', encoding='utf-8-sig') as f:
        w = csv.DictWriter(f, cols, extrasaction='ignore')
        w.writeheader()
        w.writerows(rows)

    print(f'{len(rows)} frame. Ring drops (@STAT x{stat_count}): {drops}. '
          f'Dong @F loi/bo qua: {skipped}.')
    if n_gaps or n_resets:
        missing_n = sum(g[2] for g in n_gaps)
        gap_preview = ', '.join(f'{a}->{b} (-{m})' for a, b, m in n_gaps[:5])
        extra = f' (+{len(n_gaps) - 5} khoang nua)' if len(n_gaps) > 5 else ''
        msg = f'Kiem tra thu tu n: thieu {missing_n} frame qua {len(n_gaps)} khoang dut quang'
        if n_gaps:
            msg += f' [{gap_preview}{extra}]'
        if n_resets:
            msg += f', lui/reset n: {n_resets} lan'
        print(msg)
    else:
        print(f'Kiem tra thu tu n: lien tuc ({first_n}..{last_n}, khong dut quang).')
    for (direction, proto), count in sorted(Counter((r['dir'], r['proto']) for r in rows).items()):
        print(f'  {direction} {proto}: {count}')
    for direction in ('TX', 'RX'):
        ns = sorted(r['hook_ns'] for r in rows if r['dir'] == direction)
        if ns:
            p99 = ns[int(0.99 * (len(ns) - 1))]
            print(f'Do tre hook {direction} (ns): min={ns[0]} median={ns[len(ns) // 2]} '
                  f'p99={p99} max={ns[-1]}')
    print(f'Output: {out.resolve()}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument('--port', help='COM port cua ESP, vi du COM16')
    ap.add_argument('--baud', type=int, default=921600)
    ap.add_argument('--out', type=Path, required=True, help='thu muc moi')
    ap.add_argument('--esp-ip', help='IP cua ESP (neu bo trong se lay tu dong @STAT)')
    ap.add_argument('--gap', type=float, default=GAP_S, help='khoang cach giua cac goi UDP tu PC (giay, mac dinh 0.1)')
    ap.add_argument('--from-log', type=Path, help='xuat tu log da luu, khong can ESP')
    args = ap.parse_args()
    if args.out.exists():
        ap.error('--out phai la thu muc chua ton tai')
    args.out.mkdir(parents=True)
    if args.from_log:
        export(args.from_log, args.out)
    elif args.port:
        export(collect(args), args.out)
    else:
        ap.error('can --port hoac --from-log')


if __name__ == '__main__':
    main()