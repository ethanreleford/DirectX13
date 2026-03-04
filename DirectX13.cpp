#include <DirectX13.h>

using Microsoft::WRL::ComPtr;

// --- GLOBALS ---
HWND g_hWnd = nullptr;
ComPtr<ID3D12Device> g_device;
ComPtr<ID3D12CommandQueue> g_commandQueue;
ComPtr<IDXGISwapChain3> g_swapChain;
ComPtr<ID3D12DescriptorHeap> g_rtvHeap;
UINT width = 1280;
UINT height = 720;

UINT g_rtvDescriptorSize = 0;
ComPtr<ID3D12Resource> g_renderTargets[2]; // For double buffering

ComPtr<ID3D12CommandAllocator> g_commandAllocator;
ComPtr<ID3D12GraphicsCommandList> g_commandList;

ComPtr<ID3D12Fence> g_fence;

UINT64 g_fenceValue = 0;
HANDLE g_fenceEvent = nullptr;

ComPtr<ID3D12RootSignature> g_rootSignature;
ComPtr<ID3D12PipelineState> g_pipelineState;
ComPtr<ID3D12Resource> g_vertexBuffer;
D3D12_VERTEX_BUFFER_VIEW g_vertexBufferView;

ComPtr<ID3DBlob> g_vertexShader;
ComPtr<ID3DBlob> g_pixelShader;

// 1. Setup a timer (using <chrono> or QueryPerformanceCounter)
auto lastTime = std::chrono::high_resolution_clock::now();

float g_timer = 1.01f;
float g_currentClearColor[4] = { 0.0f, 0.2f, 0.4f, 1.0f };

UINT g_frameIndex = 0;

struct Vertex {
    float position[3];
    float color[4];
};

// Define our triangle vertices
Vertex g_triangleVertices[] = {
        { { 0.0f, 0.25f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } }, // Top (Red)
        { { 0.25f, -0.25f, 0.0f }, { 0.0f, 1.0f, 0.0f, 1.0f } }, // Right (Green)
        { { -0.25f, -0.25f, 0.0f }, { 0.0f, 0.0f, 1.0f, 1.0f } } // Left (Blue)
};

void UpdateGlobalBuffer() {
    UINT8* pVertexDataBegin;
    CD3DX12_RANGE readRange(0, 0);
    g_vertexBuffer->Map(0, &readRange, reinterpret_cast<void**>(&pVertexDataBegin));
    memcpy(pVertexDataBegin, g_triangleVertices, sizeof(g_triangleVertices));
    g_vertexBuffer->Unmap(0, nullptr);
}

void createVertexBuffer() {
    const UINT vertexBufferSize = sizeof(g_triangleVertices);
    // Create the vertex buffer resource in the GPU's default heap
    CD3DX12_HEAP_PROPERTIES heapProps(D3D12_HEAP_TYPE_UPLOAD);
    CD3DX12_RESOURCE_DESC bufferDesc = CD3DX12_RESOURCE_DESC::Buffer(vertexBufferSize);
    HRESULT hr = g_device->CreateCommittedResource(
        &heapProps,
        D3D12_HEAP_FLAG_NONE,
        &bufferDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,
        IID_PPV_ARGS(&g_vertexBuffer)
    );
    if (FAILED(hr)) {
        throw std::runtime_error("Failed to create vertex buffer");
    }
    // Copy the vertex data to the buffer
    UINT8* pVertexDataBegin;
    CD3DX12_RANGE readRange(0, 0); // We do not intend to read from this resource on the CPU.
    hr = g_vertexBuffer->Map(0, &readRange, reinterpret_cast<void**>(&pVertexDataBegin));
    if (FAILED(hr)) {
        throw std::runtime_error("Failed to map vertex buffer");
    }
    memcpy(pVertexDataBegin, g_triangleVertices, vertexBufferSize);
    g_vertexBuffer->Unmap(0, nullptr);
    // Initialize the vertex buffer view
    g_vertexBufferView.BufferLocation = g_vertexBuffer->GetGPUVirtualAddress();
    g_vertexBufferView.StrideInBytes = sizeof(Vertex);
    g_vertexBufferView.SizeInBytes = vertexBufferSize;
}

void CreateRootSignature() {
    // 1. Define the Root Signature Descriptor
    // We use a flag to tell the GPU: "Hey, we're using an Input Assembler (Vertex Buffer)!"
    D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc = {};
    rootSignatureDesc.NumParameters = 0;    // No constants or textures yet
    rootSignatureDesc.pParameters = nullptr;
    rootSignatureDesc.NumStaticSamplers = 0;
    rootSignatureDesc.pStaticSamplers = nullptr;

    // THIS FLAG IS CRITICAL: Without it, your PSO will fail to create!
    rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    // 2. Serialize the signature
    // This turns the "Description" into a "Blob" the GPU can understand
    ComPtr<ID3DBlob> signature;
    ComPtr<ID3DBlob> error;
    HRESULT hr = D3D12SerializeRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error);

    if (!FAILED(hr)) {
        OutputDebugStringA("Root Signature Serialized Successfully!\n " + hr);
    }
    else {
        if (error) {
            OutputDebugStringA((char*)error->GetBufferPointer());
        }
        throw std::runtime_error("Failed to serialize Root Signature");
    }

    // 3. Create the actual Root Signature object
    hr = g_device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&g_rootSignature));

    if (!FAILED(hr)) {
        OutputDebugStringA("Root Signature Created Successfully!\n" + hr);
    }
    else {
        throw std::runtime_error("Failed to create Root Signature");
    }
}

void createPipelineState() {
    // 1. Define the Input Layout (The "12-byte" secret)
    D3D12_INPUT_ELEMENT_DESC inputElementDescs[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
    };

    // 2. Describe the PSO
    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
    psoDesc.InputLayout = { inputElementDescs, _countof(inputElementDescs) };
    psoDesc.pRootSignature = g_rootSignature.Get();

    // Attach your compiled shaders
    psoDesc.VS = CD3DX12_SHADER_BYTECODE(g_vertexShader.Get());
    psoDesc.PS = CD3DX12_SHADER_BYTECODE(g_pixelShader.Get());

    // Standard settings for a 2D triangle
    psoDesc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
    psoDesc.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
    psoDesc.DepthStencilState.DepthEnable = FALSE; // No depth testing for 2D
    psoDesc.DepthStencilState.StencilEnable = FALSE;
    psoDesc.SampleMask = UINT_MAX;
   // psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; // Draw both sides
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; // Must match your Swap Chain!
    psoDesc.SampleDesc.Count = 1;

    HRESULT hr = g_device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&g_pipelineState));
    if (FAILED(hr)) {
        // This is where the real error is!
        OutputDebugStringA("PSO Creation Failed!\n");
        return;
    }
    
}


// Compile Shaders at runtime using D3DCompileFromFile (or offline with fxc.exe)
void CompileShader() {
    
    ComPtr<ID3DBlob> errorBlob;
    HRESULT hr = D3DCompileFromFile(L"shader.hlsl", nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &g_vertexShader, &errorBlob);

    if (FAILED(hr)) {
        if (errorBlob) {
            std::cerr << "Vertex Shader Compilation Error: " << static_cast<char*>(errorBlob->GetBufferPointer()) << std::endl;
        }
        throw std::runtime_error("Failed to compile vertex shader");
    }
    hr = D3DCompileFromFile(L"shader.hlsl", nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &g_pixelShader, &errorBlob);
    if (FAILED(hr)) {
        if (errorBlob) {
            std::cerr << "Pixel Shader Compilation Error: " << static_cast<char*>(errorBlob->GetBufferPointer()) << std::endl;
        }
        throw std::runtime_error("Failed to compile pixel shader");
    }
}

// --- WINDOW PROCEDURE ---
// Documentation: Search "Window Procedures" on Microsoft Learn
LRESULT CALLBACK WindowProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, message, wParam, lParam);
}

// --- INITIALIZATION FUNCTION ---
void InitDirectX() {
    // 1. Enable Debug Layer
#if defined(_DEBUG)
    ComPtr<ID3D12Debug> debugController;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController)))) {
        debugController->EnableDebugLayer();
    }
#endif

    // 2. Create Factory and Device
    ComPtr<IDXGIFactory4> factory;
    CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, IID_PPV_ARGS(&factory));
    D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g_device));

    // 3. Create Command Queue
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    g_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&g_commandQueue));

    // 4. Create Swap Chain
    DXGI_SWAP_CHAIN_DESC1 scDesc = {};
    scDesc.Width = 1280;
    scDesc.Height = 720;
    scDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scDesc.BufferCount = 2;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scDesc.SampleDesc.Count = 1;

    ComPtr<IDXGISwapChain1> swapChain1;
    factory->CreateSwapChainForHwnd(g_commandQueue.Get(), g_hWnd, &scDesc, nullptr, nullptr, &swapChain1);
    swapChain1.As(&g_swapChain);
}

void WaitForPreviousFrame() {
    const UINT64 currentFenceValue = g_fenceValue;
    g_commandQueue->Signal(g_fence.Get(), currentFenceValue);
    g_fenceValue++;
    if (g_fence->GetCompletedValue() < currentFenceValue) {
        g_fence->SetEventOnCompletion(currentFenceValue, g_fenceEvent);
        WaitForSingleObject(g_fenceEvent, INFINITE);
    }
}

float randomFloat(float a, float b) {
    float floaty = a + static_cast <float> ((rand()) / static_cast <float> (RAND_MAX / (b - a)));
	std::cout << "Random Float: " << floaty << std::endl;
    return floaty;
}
void RenderLoop() {
    // 1. WAIT for the GPU to finish the PREVIOUS frame
    // This ensures the CommandList and Allocator are no longer in use by the GPU.
    WaitForPreviousFrame();

    // 2. TIMING & INPUT (CPU Side)
    auto currentTime = std::chrono::high_resolution_clock::now();
    float deltaTime = std::chrono::duration<float>(currentTime - lastTime).count();
    lastTime = currentTime;

    float speed = 1.0f;
    bool needsUpdate = false;
    if (GetAsyncKeyState('W') & 0x8000) { for (int i = 0; i < 3; i++) g_triangleVertices[i].position[1] += speed * deltaTime; needsUpdate = true; }
    if (GetAsyncKeyState('S') & 0x8000) { for (int i = 0; i < 3; i++) g_triangleVertices[i].position[1] -= speed * deltaTime; needsUpdate = true; }
    if (GetAsyncKeyState('A') & 0x8000) { for (int i = 0; i < 3; i++) g_triangleVertices[i].position[0] -= speed * deltaTime; needsUpdate = true; }
    if (GetAsyncKeyState('D') & 0x8000) { for (int i = 0; i < 3; i++) g_triangleVertices[i].position[0] += speed * deltaTime; needsUpdate = true; }

    // 3. SYNC DATA TO GPU
    // Safe to do now because we waited for the fence.
    if (needsUpdate) {
        UpdateGlobalBuffer();
    }

    // 4. RESET (Only safe because we called WaitForPreviousFrame and the list was Closed previously)
    g_commandAllocator->Reset();
    g_commandList->Reset(g_commandAllocator.Get(), nullptr);

    // 5. RECORD RENDERING COMMANDS
    g_frameIndex = g_swapChain->GetCurrentBackBufferIndex();

    // Transition, Clear, and Draw calls...
    D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        g_renderTargets[g_frameIndex].Get(),
        D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    g_commandList->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvHandle.ptr += (g_frameIndex * g_rtvDescriptorSize);
    g_commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
    g_commandList->ClearRenderTargetView(rtvHandle, g_currentClearColor, 0, nullptr);

    g_commandList->SetGraphicsRootSignature(g_rootSignature.Get());
    g_commandList->SetPipelineState(g_pipelineState.Get());

    D3D12_VIEWPORT viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    D3D12_RECT scissorRect = { 0, 0, (LONG)width, (LONG)height };
    g_commandList->RSSetViewports(1, &viewport);
    g_commandList->RSSetScissorRects(1, &scissorRect);

    g_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_commandList->IASetVertexBuffers(0, 1, &g_vertexBufferView);
    g_commandList->DrawInstanced(3, 1, 0, 0);

    barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        g_renderTargets[g_frameIndex].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET,
        D3D12_RESOURCE_STATE_PRESENT);
    g_commandList->ResourceBarrier(1, &barrier);

    // 6. CLOSE AND EXECUTE
    // This is the most important part to avoid your error!
    g_commandList->Close();
    ID3D12CommandList* ppCommandLists[] = { g_commandList.Get() };
    g_commandQueue->ExecuteCommandLists(_countof(ppCommandLists), ppCommandLists);

    // 7. PRESENT
    g_swapChain->Present(1, 0);
}

//Function to create the rtvs for the swap chain buffers, and store them in the g_renderTargets array for later use.
void createRVTs() {

	D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {}; // Describe the RTV Heap
    rtvHeapDesc.NumDescriptors = 2; // For double buffering
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; 
    rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    g_device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&g_rtvHeap));

    g_rtvDescriptorSize = g_device->GetDescriptorHandleIncrementSize(rtvHeapDesc.Type);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();

    for (UINT i = 0; i < 2; i++) {

        g_swapChain->GetBuffer(i, IID_PPV_ARGS(&g_renderTargets[i]));

        g_device->CreateRenderTargetView(g_renderTargets[i].Get(), nullptr, rtvHandle);

        rtvHandle.ptr += g_rtvDescriptorSize;
    }
}

void CreateCommandObjects() {
    g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_commandAllocator));
    g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_commandAllocator.Get(), nullptr, IID_PPV_ARGS(&g_commandList));
    g_commandList->Close(); // Command lists are created in the recording state. We need to close it before we can reset it later.
}

void CreateSyncObjects() {
    g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence));
    g_fenceValue = 1; // Start at 1 since 0 is already signaled
    g_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
}

// --- MAIN ENTRY POINT ---
int main() {
    srand(static_cast<unsigned int>(time(0)));
    // 1. Setup the Window (The 'hWnd')
    HINSTANCE hInstance = GetModuleHandle(NULL);
    WNDCLASSEX windowClass = { sizeof(WNDCLASSEX), CS_HREDRAW | CS_VREDRAW, WindowProc, 0, 0, hInstance, NULL, NULL, NULL, NULL, "DX12Class", NULL };
    RegisterClassEx(&windowClass);

    g_hWnd = CreateWindowEx(0, "DX12Class", "DirectX 12 Engine", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, width, height, NULL, NULL, hInstance, NULL);
    ShowWindow(g_hWnd, SW_SHOW);

    // 2. Setup DirectX
    InitDirectX();
    createRVTs();
    CreateCommandObjects();
    CreateSyncObjects();
    CompileShader();
    CreateRootSignature();
    createPipelineState();
	createVertexBuffer();
    // 3. Main Loop (Keep the window alive)
    MSG msg = {};
    while (msg.message != WM_QUIT) {
        if (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        else {
            RenderLoop();
        }
    }
    if (g_device != nullptr && g_commandQueue != nullptr) {
        WaitForPreviousFrame();
    }

    // 2. Clean up the Windows Event handle
    if (g_fenceEvent) {
        CloseHandle(g_fenceEvent);
    }
    return 0;
}