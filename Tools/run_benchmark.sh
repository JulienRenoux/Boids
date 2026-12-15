#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
UPROJECT="${PROJECT_ROOT}/BoidsUnreal.uproject"

UE_ROOT="${UE_ROOT:-/media/lhumein/Data/INF6200/UnrealEngine}"
UAT="${UE_ROOT}/Engine/Build/BatchFiles/RunUAT.sh"
CONFIG="${BOIDS_BENCH_CONFIG:-Test}"
BUILD_DIR="${PROJECT_ROOT}/Builds/Linux${CONFIG}"
BENCHMARK_LOG_FILE="${PROJECT_ROOT}/Saved/Logs/BoidsBenchmark.log"
BENCHMARK_DATA_FILE="${PROJECT_ROOT}/benchmark_data.csv"
BENCHMARK_GRAPH_FILE="${PROJECT_ROOT}/benchmark_graph.png"

SKIP_BUILD=0
for arg in "$@"; do
    case "${arg}" in
        --skip-build) SKIP_BUILD=1 ;;
        *)
            echo "Unknown argument: ${arg}" >&2
            exit 1
            ;;
    esac
done

cd "${PROJECT_ROOT}"
mkdir -p "${PROJECT_ROOT}/Saved/Logs"

if [[ ${SKIP_BUILD} -eq 0 ]]; then
    echo "Building, cooking, and staging Linux ${CONFIG} benchmark build..."
    mkdir -p "${BUILD_DIR}"
    "${UAT}" BuildCookRun \
        -project="${UPROJECT}" \
        -noP4 \
        -platform=Linux \
        -clientconfig="${CONFIG}" \
        -build -cook -stage -pak -archive \
        -archivedirectory="${BUILD_DIR}" \
        -map=/Game/BoidsLevel \
        -nocompileeditor \
        -unattended \
        -utf8output
fi

BENCHMARK_RUNNER=""
if [[ -f "${BUILD_DIR}/Linux/BoidsUnreal.sh" ]]; then
    BENCHMARK_RUNNER="${BUILD_DIR}/Linux/BoidsUnreal.sh"
elif [[ -x "${BUILD_DIR}/Linux/BoidsUnreal" ]]; then
    BENCHMARK_RUNNER="${BUILD_DIR}/Linux/BoidsUnreal"
else
    BENCHMARK_RUNNER="$(find "${BUILD_DIR}" -maxdepth 5 -type f \
        \( -name 'BoidsUnreal.sh' -o -name 'BoidsUnreal' \) 2>/dev/null | sort | head -n 1 || true)"
fi

if [[ -z "${BENCHMARK_RUNNER}" || ! -e "${BENCHMARK_RUNNER}" ]]; then
    echo "Could not find staged BoidsUnreal executable under ${BUILD_DIR}" >&2
    exit 1
fi
if [[ "${BENCHMARK_RUNNER}" == *.sh ]]; then
    chmod +x "${BENCHMARK_RUNNER}"
fi

echo "Using staged benchmark executable: ${BENCHMARK_RUNNER}"
rm -f "${BENCHMARK_DATA_FILE}" "${BENCHMARK_GRAPH_FILE}"

export DISPLAY="${DISPLAY:-:1}"
"${BENCHMARK_RUNNER}" \
    -BoidsBenchmark \
    -BoidsBenchmarkOutput="${BENCHMARK_DATA_FILE}" \
    -windowed -ResX=1280 -ResY=720 \
    -log -stdout -NoSplash -nosound -nohmd \
    > "${BENCHMARK_LOG_FILE}" 2>&1

if [[ ! -f "${BENCHMARK_DATA_FILE}" ]]; then
    echo "Benchmark did not produce ${BENCHMARK_DATA_FILE}. See ${BENCHMARK_LOG_FILE}." >&2
    exit 1
fi

python3 "${SCRIPT_DIR}/generate_benchmark_graph.py" \
    "${BENCHMARK_DATA_FILE}" \
    "${PROJECT_ROOT}"

echo "Benchmark data:    ${BENCHMARK_DATA_FILE}"
echo "Benchmark log:     ${BENCHMARK_LOG_FILE}"
echo "Benchmark graph:   ${BENCHMARK_GRAPH_FILE}"
