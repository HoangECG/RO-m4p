# Sinh file TXT tieng Viet mau de thu bo doc khi the nho chua co sach.
# Dung: python make_sample_txt.py ../firmware/main/sample_vi.txt
import sys
import unicodedata

VOWELS = "aăâeêioôơuưy"
TONES = ["", "\u0301", "\u0300", "\u0309", "\u0303", "\u0323"]  # ngang, sac, huyen, hoi, nga, nang

PARAGRAPHS = [
    "Buổi sáng ở làng bắt đầu bằng tiếng gà gáy và mùi khói bếp. Bà cụ Tư dậy từ lúc trời còn mờ sương, "
    "quét sân, nhóm lửa, rồi ngồi têm trầu bên hiên nhà nhìn ra con đường đất chạy dọc bờ ruộng.",
    "Thằng Tí lên tám, năm nay học lớp hai. Nó thích nhất là những ngày mưa, khi nước ngập sân và lũ cá rô "
    "theo dòng nước lách vào tận bậc thềm. \"Bà ơi, cho cháu ra đồng một lát!\" — nó nài nỉ, mắt sáng rỡ.",
    "Người ta bảo đọc sách là đi một chuyến xa mà không cần rời ghế. Mỗi trang giấy mở ra một khung cửa: "
    "có khi là phố cổ rêu phong, có khi là biển khơi lộng gió, có khi chỉ là một góc bếp ấm áp ngày đông.",
    "Chiều xuống, dòng sông đổi màu theo từng phút: vàng nhạt, cam đỏ, tím sẫm, rồi lặng lẽ chìm vào bóng tối. "
    "Mấy chiếc thuyền nan neo sát bờ, đèn dầu leo lét, tiếng mái chèo khua nước nghe rất khẽ.",
    "Ông giáo già vẫn giữ thói quen chép lại những câu ông thích vào một quyển vở kẻ ô. Chữ ông nghiêng nghiêng, "
    "đều tăm tắp, nét thanh nét đậm rõ ràng; học trò cũ về thăm, ai cũng xin được xem quyển vở ấy.",
]


def main() -> None:
    out = []
    out.append("RO-m4p: văn bản thử cho bộ đọc")
    out.append("")
    out.append("Mọi chữ có dấu của tiếng Việt, dạng dựng sẵn (NFC):")
    for upper in (False, True):
        rows = []
        for v in VOWELS:
            base = v.upper() if upper else v
            rows.append(" ".join(unicodedata.normalize("NFC", base + t) for t in TONES))
        out.append("  ".join(rows) + (" Đ" if upper else " đ"))
    out.append("")
    out.append("Cùng một câu ở dạng tách dấu (NFD), dấu phải nằm đúng trên chữ:")
    out.append(unicodedata.normalize("NFD", "Tiếng Việt: những cánh đồng lúa chín vàng trải rộng đến tận chân trời."))
    out.append("")
    out.append("Một từ dài hơn một dòng phải được cắt: " + "0123456789" * 9)
    out.append("")
    for chapter in range(1, 9):
        out.append(f"Chương {chapter}")
        out.append("")
        for i in range(12):
            out.append(f"({chapter}.{i + 1}) " + PARAGRAPHS[(chapter + i) % len(PARAGRAPHS)])
        out.append("")
    out.append("HẾT.")
    with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out) + "\n")


main()
