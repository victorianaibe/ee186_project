
import SwiftUI

struct ContentView: View {
    @StateObject private var bluetooth = BluetoothManager()

    // Color palette
    private let blush = Color(red: 248/255, green: 220/255, blue: 230/255)
    private let cream = Color(red: 255/255, green: 249/255, blue: 241/255)
    private let petal = Color(red: 233/255, green: 160/255, blue: 184/255)
    private let rose = Color(red: 185/255, green: 78/255, blue: 120/255)
    private let berry = Color(red: 136/255, green: 59/255, blue: 89/255)

    var body: some View {
        GeometryReader { geometry in
            VStack(spacing: 10) {
                header

                HStack(spacing: 28) {
                    photoFrame
                        .frame(width: geometry.size.width * 0.44)

                    VStack(spacing: 14) {
                        if !bluetooth.isConnected {
                            readyView
                        } else {
                            switch bluetooth.state {
                            case .idle:
                                readyView
                            case .capturing:
                                capturingView
                            case .receiving:
                                receivingView
                            case .preview:
                                previewView
                            case .printing:
                                printingView
                            }
                        }
                    }
                    .frame(maxWidth: .infinity)
                }
                .frame(maxHeight: .infinity)

                Text("made with love -sabrina, malvika & victoria ♡")
                    .font(.system(size: 11, design: .serif))
                    .italic()
                    .foregroundStyle(berry)
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 10)
            .offset(y: 12)
        }
        .background(blush.ignoresSafeArea())
        .foregroundStyle(berry)
        .preferredColorScheme(.light)
    }

    // MARK: - Header
    private var header: some View {
        HStack {
            Image(systemName: "heart.fill")
                .font(.system(size: 14))
                .foregroundStyle(rose)

            Text("EE186 PHOTOBOOTH")
                .font(.system(size: 13, weight: .semibold,
                              design: .rounded))
                .tracking(3)

            Spacer()

            Circle()
                .fill(bluetooth.isConnected ? Color.green : petal)
                .frame(width: 8, height: 8)

            Text(bluetooth.isConnected ? "Connected" : bluetooth.status)
                .font(.system(size: 11, design: .rounded))
                .lineLimit(1)
        }
    }

    // MARK: - Photo frame
    private var photoFrame: some View {
        VStack(spacing: 8) {
            ZStack {
                RoundedRectangle(cornerRadius: 4)
                    .fill(blush.opacity(0.45))

                switch bluetooth.state {
                case .receiving:
                    loadingAnimation

                case .capturing:
                    VStack(spacing: 16) {
                        Image(systemName: "camera.aperture")
                            .font(.system(size: 48))
                            .foregroundStyle(rose)

                        ProgressView()
                            .tint(rose)
                    }

                case .preview, .printing:
                    if let image = bluetooth.image {
                        Image(uiImage: image)
                            .resizable()
                            .interpolation(.none)
                            .scaledToFit()
                    }

                case .idle:
                    VStack(spacing: 12) {
                        Image(systemName: "camera.fill")
                            .font(.system(size: 48))
                            .foregroundStyle(rose)

                        Text("✧  ♡  ✧")
                            .font(.system(size: 20))
                            .foregroundStyle(petal)
                    }
                }
            }
            .aspectRatio(4/3, contentMode: .fit)

            Text("a little gift from us to you ♡")
                .font(.system(size: 13, design: .serif))
                .italic()
        }
        .padding(10)
        .background(cream)
        .clipShape(RoundedRectangle(cornerRadius: 6))
        .shadow(color: berry.opacity(0.15), radius: 10, y: 5)
    }

    // MARK: - Ready screen
    private var readyView: some View {
        VStack(spacing: 14) {
            heading(bluetooth.isConnected
                    ? "Ready to make a memory?"
                    : "Hello, cutie!")

            Text(bluetooth.isConnected
                 ? "Press the camera button to take your photo."
                 : "Let's connect to the photobooth.")
                .font(.system(size: 14, design: .rounded))
                .multilineTextAlignment(.center)

            if bluetooth.isConnected {
                Label("Ready to capture", systemImage: "camera.fill")
                    .font(.system(size: 15, weight: .semibold,
                                  design: .rounded))
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 13)
                    .foregroundStyle(rose)
                    .background(cream)
                    .clipShape(Capsule())
            } else {
                pinkButton("Connect", icon: "heart.fill") {
                    bluetooth.scan()
                }
            }
        }
    }

    // MARK: - Capturing screen
    private var capturingView: some View {
        VStack(spacing: 14) {
            heading("Say cheese!")

            Text("Capturing your little memory...")
                .font(.system(size: 14, design: .rounded))
                .multilineTextAlignment(.center)

            Label("Camera capturing", systemImage: "camera.fill")
                .font(.system(size: 15, weight: .medium,
                              design: .rounded))
                .frame(maxWidth: .infinity)
                .padding(.vertical, 13)
                .foregroundStyle(rose)
                .background(cream)
                .clipShape(Capsule())

            Text("✧  ♡  ✧")
                .font(.system(size: 20))
                .foregroundStyle(petal)
        }
    }

    // MARK: - Receiving screen
    private var loadingAnimation: some View {
        ZStack {
            Circle()
                .stroke(petal.opacity(0.35), lineWidth: 6)

            Circle()
                .trim(from: 0, to: min(bluetooth.progress, 1))
                .stroke(rose, style: StrokeStyle(
                    lineWidth: 6, lineCap: .round))
                .rotationEffect(.degrees(-90))
                .animation(.linear(duration: 0.15),
                           value: bluetooth.progress)

            Image(systemName: "heart.fill")
                .font(.system(size: 30))
                .foregroundStyle(petal)
        }
        .frame(width: 100, height: 100)
    }

    private var receivingView: some View {
        VStack(spacing: 12) {
            heading("Developing your memory...")

            Text("Just a little while longer...")
                .font(.system(size: 14, design: .rounded))

            ProgressView(value: min(bluetooth.progress, 1))
                .tint(rose)

            Text("\(Int(bluetooth.progress * 100))%")
                .font(.system(size: 18, weight: .semibold,
                              design: .rounded))
                .monospacedDigit()
        }
    }

    // MARK: - Preview screen
    private var previewView: some View {
        VStack(spacing: 12) {
            heading("Tada!")

            Text("Some moments are worth keeping.")
                .font(.system(size: 13, design: .rounded))
                .multilineTextAlignment(.center)

            pinkButton("Print my photo!", icon: "heart.fill") {
                bluetooth.approveImage()
            }

            Button {
                bluetooth.rejectImage()
            } label: {
                Label("Let's retake it", systemImage: "arrow.counterclockwise")
                    .font(.system(size: 15, weight: .medium,
                                  design: .rounded))
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 11)
                    .foregroundStyle(berry)
                    .overlay {
                        Capsule()
                            .stroke(rose, lineWidth: 1.5)
                    }
            }

            Text(String(format: "Developed in %.2f seconds ♡",
                        bluetooth.elapsedTime))
                .font(.system(size: 10, design: .rounded))
                .opacity(0.7)
        }
    }

    // MARK: - Printing screen
    private var printingView: some View {
        VStack(spacing: 14) {
            Image(systemName: "printer.fill")
                .font(.system(size: 38))
                .foregroundStyle(rose)

            heading("Making it yours...")

            Text("Your little memory is printing!")
                .font(.system(size: 14, design: .rounded))
                .multilineTextAlignment(.center)

            ProgressView()
                .tint(rose)

            Text("Made with love, just for you ♡")
                .font(.system(size: 12, design: .serif))
                .italic()
        }
    }

    // MARK: - Reusable components
    private func heading(_ title: String) -> some View {
        Text(title)
            .font(.system(size: 30, weight: .semibold,
                          design: .serif))
            .italic()
            .multilineTextAlignment(.center)
            .minimumScaleFactor(0.6)
    }

    private func pinkButton(
        _ title: String,
        icon: String,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            Label(title, systemImage: icon)
                .font(.system(size: 15, weight: .semibold,
                              design: .rounded))
                .frame(maxWidth: .infinity)
                .padding(.vertical, 13)
                .foregroundStyle(.white)
                .background(rose)
                .clipShape(Capsule())
        }
    }
}
