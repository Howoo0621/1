import SwiftUI
import CoreImage.CIFilterBuiltins

/// 数据导出 tab: local HTTP server controls (PC types the phone's IP in a
/// browser to download), a QR code of the URL, and the saved CSV files.
struct ExportView: View {
    @ObservedObject var exporter: ExportServer
    @Binding var share: ShareItems?

    struct ExportFile: Identifiable {
        let url: URL
        let size: Int64
        let date: Date
        var id: String { url.lastPathComponent }
        /// Data-profile prefix encoded in the filename.
        var profile: String {
            SessionRecorder.profile(ofFileNamed: url.lastPathComponent) ?? "未分组"
        }
    }

    @State private var files: [ExportFile] = []
    @State private var qr: UIImage?

    var body: some View {
        ZStack {
            Theme.bg.ignoresSafeArea()
            ScrollView {
                VStack(spacing: 12) {
                    VStack(spacing: 2) {
                        Text("数据导出")
                            .font(.system(size: 22, weight: .bold))
                            .foregroundColor(Theme.ink)
                        Text("电脑与手机连接同一 Wi‑Fi，在浏览器输入下方地址即可下载 CSV")
                            .font(.system(size: 12))
                            .foregroundColor(Theme.sub)
                            .multilineTextAlignment(.center)
                    }
                    .frame(maxWidth: .infinity)
                    .padding(.top, 4)

                    serverCard
                    filesCard
                }
                .padding(12)
            }
        }
        .onAppear {
            refreshFiles()
            regenerateQR()
        }
        .onChange(of: exporter.address) { _ in regenerateQR() }
    }

    // MARK: server

    private var serverCard: some View {
        Card(title: "本机服务器（\(exporter.running ? "运行中" : "已停止")）") {
            PrimaryButton(label: exporter.running ? "停止服务器" : "启动服务器",
                          color: exporter.running ? Theme.warn : Theme.accent) {
                exporter.toggle()
            }
            if let addr = exporter.address {
                VStack(alignment: .leading, spacing: 8) {
                    Text("电脑浏览器打开（或手机扫码验证）:")
                        .font(.system(size: 12))
                        .foregroundColor(Theme.sub)
                    Text(addr)
                        .font(.system(size: 22, weight: .bold).monospacedDigit())
                        .foregroundColor(Theme.ink)
                        .textSelection(.enabled)
                        .minimumScaleFactor(0.5)
                        .lineLimit(1)
                    if exporter.activePort != 80, exporter.activePort != 0 {
                        Text("端口 80 被占用，已改用 \(String(exporter.activePort)) — 地址需带端口号")
                            .font(.system(size: 12))
                            .foregroundColor(Theme.warn)
                    }
                    if let qr {
                        Image(uiImage: qr)
                            .interpolation(.none)
                            .resizable()
                            .scaledToFit()
                            .frame(width: 132, height: 132)
                            .frame(maxWidth: .infinity)
                    }
                }
            } else {
                Text("启动后此处显示手机 IP 地址；直接在电脑浏览器地址栏输入该 IP 即可看到文件列表。")
                    .font(.system(size: 12))
                    .foregroundColor(Theme.sub)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if let e = exporter.lastError {
                Text(e).font(.system(size: 12)).foregroundColor(Theme.warn)
            }
            Text("其他方式：数据线连接后在 Finder 的“文件”标签页拷贝；或在文件列表中点分享（隔空投送）。")
                .font(.system(size: 11))
                .foregroundColor(Theme.sub)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    // MARK: files

    /// Files grouped by data profile, newest group member first.
    private var grouped: [(profile: String, files: [ExportFile])] {
        Dictionary(grouping: files, by: \.profile)
            .map { (profile: $0.key, files: $0.value) }
            .sorted { $0.profile < $1.profile }
    }

    private var filesCard: some View {
        Card(title: "已导出文件（\(files.count)）") {
            HStack {
                Spacer()
                Button {
                    refreshFiles()
                } label: {
                    Label("刷新", systemImage: "arrow.clockwise")
                        .font(.system(size: 13))
                }
            }
            PrimaryButton(label: "批量导出全部 Profile（\(files.count) 个文件）",
                          color: Theme.ink,
                          enabled: !files.isEmpty) {
                share = ShareItems(urls: files.map(\.url))
            }
            if files.isEmpty {
                Text("暂无 CSV 文件 — 在“标定”页记录并停止后自动保存到此处。")
                    .font(.system(size: 13))
                    .foregroundColor(Theme.sub)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.vertical, 8)
            }
            ForEach(grouped, id: \.profile) { group in
                VStack(alignment: .leading, spacing: 4) {
                    HStack {
                        Text(group.profile)
                            .font(.system(size: 12, weight: .semibold))
                            .foregroundColor(Theme.accent)
                        Spacer()
                        Button {
                            share = ShareItems(urls: group.files.map(\.url))
                        } label: {
                            Label("导出该组", systemImage: "square.and.arrow.up")
                                .font(.system(size: 12))
                        }
                    }
                    .padding(.top, 6)
                    ForEach(group.files) { f in
                        HStack(spacing: 10) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(f.url.lastPathComponent)
                                    .font(.system(size: 13, weight: .semibold).monospacedDigit())
                                    .foregroundColor(Theme.ink)
                                    .lineLimit(1)
                                    .minimumScaleFactor(0.7)
                                Text("\(sizeText(f.size)) · \(dateText(f.date))")
                                    .font(.system(size: 11).monospacedDigit())
                                    .foregroundColor(Theme.sub)
                            }
                            Spacer()
                            Button {
                                share = ShareItems(urls: [f.url])
                            } label: {
                                Image(systemName: "square.and.arrow.up")
                                    .font(.system(size: 16))
                                    .foregroundColor(Theme.accent)
                            }
                            Button {
                                delete(f)
                            } label: {
                                Image(systemName: "trash")
                                    .font(.system(size: 15))
                                    .foregroundColor(Theme.warn)
                            }
                        }
                        .padding(.vertical, 4)
                    }
                }
            }
        }
    }

    // MARK: helpers

    private func refreshFiles() {
        let fm = FileManager.default
        let urls = (try? fm.contentsOfDirectory(
            at: ExportServer.documentsURL,
            includingPropertiesForKeys: [.fileSizeKey, .contentModificationDateKey]))
            ?? []
        files = urls
            .filter { $0.pathExtension == "csv" }
            .compactMap { url in
                let vals = try? url.resourceValues(forKeys: [.fileSizeKey, .contentModificationDateKey])
                return ExportFile(url: url,
                                  size: Int64(vals?.fileSize ?? 0),
                                  date: vals?.contentModificationDate ?? .distantPast)
            }
            .sorted { $0.date > $1.date }
    }

    private func delete(_ f: ExportFile) {
        try? FileManager.default.removeItem(at: f.url)
        refreshFiles()
    }

    private func regenerateQR() {
        guard let addr = exporter.address, addr.hasPrefix("http") else {
            qr = nil
            return
        }
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(addr.utf8)
        guard let out = filter.outputImage?
            .transformed(by: CGAffineTransform(scaleX: 8, y: 8)),
            let cg = CIContext().createCGImage(out, from: out.extent) else {
            qr = nil
            return
        }
        qr = UIImage(cgImage: cg)
    }

    private func sizeText(_ bytes: Int64) -> String {
        ByteCountFormatter.string(fromByteCount: bytes, countStyle: .file)
    }

    private func dateText(_ d: Date) -> String {
        let fmt = DateFormatter()
        fmt.dateFormat = "MM-dd HH:mm"
        return fmt.string(from: d)
    }
}
