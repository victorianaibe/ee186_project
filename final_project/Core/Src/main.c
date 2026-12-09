/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "ov2640_regs.h" /* camera sensor settings */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tjpgd.h"
#include "banners.h"

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef struct {
    uint8_t *src; 	// source image
    uint32_t len; 	// source image length
    int pos; 		// position in the array
} JPG_IO;

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define IMG_WIDTH_PX 320
#define IMG_HEIGHT_PX 240
#define PRINTER_WIDTH_BYTES (IMG_WIDTH_PX / 8)
#define PRINTER_MODE 0

// downsampled preview for BLE
#define PREVIEW_WIDTH 240
#define PREVIEW_HEIGHT 180
#define PREVIEW_BITS 4
#define PREVIEW_SIZE (PREVIEW_WIDTH * PREVIEW_HEIGHT * PREVIEW_BITS / 8)

// button
#define BUTTON_GPIO GPIO_PIN_7
#define FLASH_COUNTDOWN_SEC 3

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
I2C_HandleTypeDef hi2c1;

UART_HandleTypeDef hlpuart1;
UART_HandleTypeDef huart2;
UART_HandleTypeDef huart3;

SPI_HandleTypeDef hspi1;
DMA_HandleTypeDef hdma_spi1_rx;
DMA_HandleTypeDef hdma_spi1_tx;

/* USER CODE BEGIN PV */
uint8_t photo[40000]; /* 40,000 bytes of RAM this is where the photo ends up and the DMA writes to this  */
volatile uint32_t len=0; /* this is the size of the image */
volatile uint8_t pressed=0;/* this is 1 if the button is pressed and the interrupt sets it and we use it in the main loop */
volatile uint8_t dma_complete=0; /* this is 1 if the photo has been transferred, triggered by the interrupt */

uint8_t gray[100000]; // 100,000 bytes of ram (Need 320 x 240 total)
uint8_t jpgd_work[8192]; // up to 3092 bytes for jpg decoding work
uint8_t bitmap[PRINTER_WIDTH_BYTES * IMG_HEIGHT_PX];
static uint8_t packed_preview[PREVIEW_SIZE]; // allocating 21,600 bytes, each holding two 4-bit pixel values

// state variables for main loop
uint8_t capture_in_progress = 0; // to prevent another capture
uint8_t photo_ready = 0; // valid preview is available 
uint8_t awaiting_decision = 0; // awaiting user decision on approval/rejection
uint8_t rx_data; // received data from UART

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_SPI1_Init(void);
static void MX_I2C1_Init(void);
static void MX_LPUART1_UART_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_USART3_UART_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* write to 1 register on the camera using SPI takes in a register and the val to put in it */
void cam_write(uint8_t reg, uint8_t val){
	/* we are writing 2 bytes where the first is the register with the top bit set to 1 and the val */
	uint8_t b[2] = {reg | 0x80, val};
	/* sets d14 the cs pin low so that the camera starts listening */
	HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_RESET);
	/* transmit over SPI */
	HAL_SPI_Transmit(&hspi1, b, 2, 10);
	/* sets d14 the cs pin high so that the camera knows we are done */
	HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_SET);
}

/* read one register from the cam board over spi*/
uint8_t cam_read(uint8_t reg){
	/* tx is what we send (the register + filler) and we get back rx[2] gets stored in rx */
	uint8_t tx[2] = {reg, 0}, rx[2];
	HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_RESET);
	HAL_SPI_TransmitReceive(&hspi1, tx, rx, 2, 10);
	HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_SET);
	/* the second byte is the value */
	return rx[1];
}

/* when DMA is done this automatically gets called and we set the camera to cs to high */
void HAL_SPI_RxCpltCallback(SPI_HandleTypeDef *hspi){
	HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_SET);
//	print_photo = 1;
//	printf("Attempting to print photo \r\n");
	dma_complete = 1;
}

/* sets pressed to 1 when button is pressed*/
void HAL_GPIO_EXTI_Callback(uint16_t pin){
	printf("Button pressed \r\n");
	pressed=1;
}

/* uses tables to configure the cam sensor*/
void sensor_table(const struct sensor_reg table[]){
	int i=0;

	while(!(table[i].reg == 0xFF && table[i].val == 0xFF)){
		uint8_t message[2];
		message[0] = table[i].reg;
		message[1] = table[i].val;
		/* takes the register and the value and sends to the cam over I2C*/
		HAL_I2C_Master_Transmit(&hi2c1, 0x60, message, 2, 10);

		i = i+1;

	}
}

int __io_putchar(int ch) {
    HAL_UART_Transmit(&hlpuart1, (uint8_t *)&ch, 1, HAL_MAX_DELAY);
    return ch;
}

void init_printer() {
	uint8_t init[] = {0x1B, 0x40}; // init (ESC @)
	HAL_Delay(500); // delay in case printer needs to boot (not necessary but could be useful)
	HAL_UART_Transmit(&huart3, init, sizeof(init), HAL_MAX_DELAY);
}

void center_printer() {
    uint8_t center[] = {0x1B, 0x61, 0x01}; // center (ESC a 1)
   	HAL_UART_Transmit(&huart3, center, sizeof(center), HAL_MAX_DELAY);
}

void load_nv_image(const uint8_t bitmap[], uint32_t width_px, uint32_t height_px, uint32_t len) {
    // xL xH yL yH
	uint8_t load_nv_image_header[] = {
		  width_px / 8, 0, height_px / 8, 0 
	};
	HAL_UART_Transmit(&huart3, load_nv_image_header, sizeof(load_nv_image_header), HAL_MAX_DELAY);
	HAL_UART_Transmit(&huart3, bitmap, len, HAL_MAX_DELAY);
}

void load_nv_images() {
    // 0x1C 0x71 n 
    uint8_t load_nv_images_command[] = {
		  0x1C, 0x71, 0x02
	};
	HAL_UART_Transmit(&huart3, load_nv_images_command, sizeof(load_nv_images_command), HAL_MAX_DELAY);
    load_nv_image(main_quad_banner, 320, 80, sizeof(main_quad_banner));
    load_nv_image(cute_banner, 320, 96, sizeof(cute_banner));
}

void print_nv_image(uint8_t n) {
    uint8_t print_nv_image[] = {
        0x1C, 0x70, n, 0x00
	};
   	HAL_UART_Transmit(&huart3, print_nv_image, sizeof(print_nv_image), HAL_MAX_DELAY);
}

void print_image(const uint8_t bitmap[], uint32_t len) {
	const int num_rows = len / PRINTER_WIDTH_BYTES;

	print_nv_image(2);

	HAL_UART_Transmit(&huart3, "\n", sizeof("\n"), HAL_MAX_DELAY);
	
	// 0x1D 0x76 0x30 m xL xH yL yH
	uint8_t print_image_header[] = {
		  0x1D, 0x76, 0x30, PRINTER_MODE,
		  PRINTER_WIDTH_BYTES, 0,
		  num_rows, 0
	};
	HAL_UART_Transmit(&huart3, print_image_header, sizeof(print_image_header), HAL_MAX_DELAY);
	HAL_UART_Transmit(&huart3, bitmap, len, HAL_MAX_DELAY);
}

size_t jpgd_in_func(
	JDEC* jdec,       /* Pointer to the decompression object */
	uint8_t* buff,    /* Pointer to buffer to store the read data */
	size_t ndata
) {
	JPG_IO *io = (JPG_IO *)jdec->device;

	int bytes_left = io->len - io->pos;
	if (ndata > bytes_left) ndata = bytes_left;

	if (buff) memcpy(buff, io->src + io->pos, ndata);
	io->pos += ndata;

	return ndata;
}

int out_func (
	JDEC* jdec,    /* Pointer to the decompression object */
	void* bitmap,  /* Bitmap to be output */
	JRECT* rect    /* Rectangle to output */
) {
	uint8_t *src = (uint8_t *)bitmap;
	uint16_t width = rect->right - rect->left + 1;
	for (uint16_t y = rect->top; y <= rect->bottom; y+= 1) {
		memcpy(&gray[y * IMG_WIDTH_PX + rect->left], src, width);
		src += width;
	}
	return 1;
}

int convert_to_grayscale(const uint8_t* jpg, uint32_t len) {
	memset(gray, 0, sizeof(gray)); // clear array beforehand
	JDEC jdec;
	JRESULT res;
	JPG_IO io = {jpg, len, 0};

	printf("Starting conversion to grayscale \r\n");

    res = jd_prepare(&jdec, jpgd_in_func, jpgd_work, sizeof(jpgd_work), &io);

    if (res != JDR_OK) {
        printf("jd_prepare failed: %d\r\n", res);
    	return -1; // ERROR: something has gone wrong with taking in input!
    }

	if (jdec.width > IMG_WIDTH_PX || jdec.height > 240) {
	    printf("image too big for gray[]\r\n");
	    return -3;
	}

	printf("Beginning decoding! \r\n");
	uint32_t t0 = HAL_GetTick();
    res = jd_decomp(&jdec, out_func, 0);
    printf("decomp result %d in %lu ms\r\n", res, HAL_GetTick() - t0);

    if (res != JDR_OK) {
    	printf("jd_decomp failed: %d\r\n", res);
    	return -2; // ERROR: something has gone wrong decoding!
    }

    return 0; // image is finished -> in gray[]
}

// downsampling function for 320 x 240 image --> 240 x 180 preview
// nearest neighbor downsampling, since computationally efficient and simple
void prepare_preview(const uint8_t *src, uint8_t *dst) {
    uint32_t idx = 0;
    // vertical downsampling
    for (uint32_t y = 0; y < PREVIEW_HEIGHT; y++) { 
        uint32_t src_y = y * IMG_HEIGHT_PX / PREVIEW_HEIGHT; // preview y coord

        // horizontal downsampling
        for (uint32_t x = 0; x < PREVIEW_WIDTH; x += 2) {
            uint32_t src_x1 = x * IMG_WIDTH_PX / PREVIEW_WIDTH; // preview x coord for first pixel
            uint32_t src_x2 = (x + 1) * IMG_WIDTH_PX / PREVIEW_WIDTH; // preview x coord for second pixel

            // accessing original pixels
            uint8_t p1 = src[src_y * IMG_WIDTH_PX + src_x1];
            uint8_t p2 = src[src_y * IMG_WIDTH_PX + src_x2];
            
            // lossy compression, dropping lower 4 bits of each pizel
            dst[idx++] = (p1 & 0xF0) | (p2 >> 4); // packing two 4-bit pixels into one byte
        }
    }
}

void atkinson_dithering(const uint8_t *pixels, uint8_t *bitmap, uint32_t width, uint32_t len_gray) {
	const uint32_t N = 2 * width;
	int16_t err[N];
	const uint32_t offsets[6] = {1, 2, width-1, width, width + 1, 2*width};

	memset(err, 0, N * sizeof(err[0]));
	memset(bitmap, 0, len_gray / 8);

	printf("Starting to dither!\r\n");
	uint32_t t0 = HAL_GetTick();

	for (uint32_t i = 0; i < len_gray; i++) {
		int pix = pixels[i] + err[i % N];
		err[i % N] = 0; // rbq -> reuse the spot once it's been processed

		int white = pix > 127;
		int cur_err = (pix - (white ? 255 : 0)) / 8; // 1/8 error

		for (int j = 0; j < 6; j++) {
			err[(i + offsets[j]) % N] += cur_err;
		}

		if (!white) {
			bitmap[i / 8] |= 0x80 >> (i % 8);
		}
	}
	printf("Finished dithering in %lu ms\r\n", HAL_GetTick() - t0);
}

// button flash sequence
void flash_countdown_sequence() {

	for (int i = 0; i < FLASH_COUNTDOWN_SEC - 1; i++) {
		HAL_GPIO_WritePin(GPIOF, BUTTON_GPIO, 1);
		HAL_Delay(700);
		HAL_GPIO_WritePin(GPIOF, BUTTON_GPIO, 0);
		HAL_Delay(300);
	}
	HAL_GPIO_WritePin(GPIOF, BUTTON_GPIO, 1);
	HAL_Delay(2000);
	HAL_GPIO_WritePin(GPIOF, BUTTON_GPIO, 0);
	HAL_Delay(100);
	HAL_GPIO_WritePin(GPIOF, BUTTON_GPIO, 1);
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DMA_Init();
  MX_SPI1_Init();
  MX_I2C1_Init();
  MX_LPUART1_UART_Init();
  MX_USART2_UART_Init();
  MX_USART3_UART_Init();
  /* USER CODE BEGIN 2 */
  /* set cs high to clear */
  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_SET);
  HAL_Delay(100);

  /* write x80 to x07 to clear*/
  cam_write(0x07, 0x80);
  HAL_Delay(100);
  /* write x80 to x07 to release*/
  cam_write(0x07, 0x00);
  HAL_Delay(100);

  /* set default settings to sensor*/
  uint8_t reset1[2] = {0xFF, 0x01};
  uint8_t reset2[2] = {0x12, 0x80};
  HAL_I2C_Master_Transmit(&hi2c1, 0x60, reset1, 2, 10);
  HAL_I2C_Master_Transmit(&hi2c1, 0x60, reset2, 2, 10);
  HAL_Delay(100);

  /* load settings*/
  sensor_table(OV2640_JPEG_INIT);
  sensor_table(OV2640_YUV422);
  sensor_table(OV2640_JPEG);

  uint8_t bank[2] = {0xFF, 0x01};
  uint8_t reg15[2] = {0x15, 0x00};
  HAL_I2C_Master_Transmit(&hi2c1, 0x60, bank, 2, 10);
  HAL_I2C_Master_Transmit(&hi2c1, 0x60, reg15, 2, 10);

  sensor_table(OV2640_320x240_JPEG);

  HAL_Delay(1000);
  init_printer();
  center_printer();

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1) {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
	  if (pressed) {
		pressed = 0;

        if (!capture_in_progress && !photo_ready) {
            capture_in_progress = 1; // prevents another capture from starting
            uint8_t msg = 'C';
            HAL_UART_Transmit(&huart2, &msg, 1, 100);
            printf("Starting camera capture...\r\n");
            /* clear last photo*/
            cam_write(0x04, 0x01);

            flash_countdown_sequence();

            /* start capture*/
            cam_write(0x04, 0x02);
            /* check to see if the photo is done*/
            while(!(cam_read(0x41) & 0x08)){}
            HAL_GPIO_WritePin(GPIOF, BUTTON_GPIO, 0);
            /* the camera holds size of the photo in 3 registers  */
            len = cam_read(0x42)| (cam_read(0x43) << 8) |((cam_read(0x44) & 0x7F) << 16);
            if(len > sizeof(photo)) len = sizeof(photo);
            /* 0x3c is the camera's burst read command*/
            uint8_t cmd = 0x3C;
            /* set low (we are streaming)*/
            HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_RESET);
            HAL_SPI_Transmit(&hspi1, &cmd, 1, 10);
            HAL_SPI_Receive_DMA(&hspi1, photo, len);
	    }
      }
	  if (dma_complete) {
		  dma_complete = 0;
		  int res = convert_to_grayscale(photo, len);
		  if (res == 0) {
            // ble integration
            uint32_t start = HAL_GetTick();
            prepare_preview(gray, packed_preview);
            printf("Preprocessing time: %lu ms\r\n", HAL_GetTick() - start);
            photo_ready = 1; // valid preview is available
            uint8_t msg = 'V';
            HAL_UART_Transmit(&huart2, &msg, 1, 100);
            printf("Photo is ready for BLE transmission!\r\n");
            fflush(stdout);

		  } else {
			  printf("Converting to grayscale failed! \r\n");
		  }

		  memset(photo, 0, sizeof(photo));
		  capture_in_progress = 0; // allow another capture to start
	  }
    // BLE command handling
    if (HAL_UART_Receive(&huart2, &rx_data, 1, 1) == HAL_OK) {
        if (rx_data == 'I') {
            if (photo_ready) {
                printf("Starting compressed image transmission...\r\n");
                uint32_t start = HAL_GetTick();
                HAL_StatusTypeDef status = HAL_UART_Transmit(&huart2, packed_preview, sizeof(packed_preview), 30000);
                uint32_t elapsed = HAL_GetTick() - start;
                printf("UART status: %d\r\n", status);
                printf("Image transfer time: %lu ms\r\n", elapsed);
                if (status == HAL_OK) {
                    awaiting_decision = 1;
                }
            } else {
                printf("No photo ready for transmission.\r\n");
            }
        }
        else if (rx_data == 'P') {
            if (photo_ready && awaiting_decision) {
                printf("Photo approved! Printing...\r\n");
                // existing printer pipeline
                atkinson_dithering(gray, bitmap, IMG_WIDTH_PX, IMG_WIDTH_PX * IMG_HEIGHT_PX);
                print_image(bitmap, sizeof(bitmap));
                // reset for next capture
                awaiting_decision = 0;
                photo_ready = 0;
                pressed = 0;
                uint8_t msg = 'D';
                HAL_UART_Transmit(&huart2, &msg, 1, 100);
            }
        }
        else if (rx_data == 'R') {
            if (photo_ready && awaiting_decision) {
                printf("Photo rejected.\r\n");
                // reset for next capture
                awaiting_decision = 0;
                photo_ready = 0;
                pressed = 0;
            }
        }
    }
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_MSI;
  RCC_OscInitStruct.MSIState = RCC_MSI_ON;
  RCC_OscInitStruct.MSICalibrationValue = 0;
  RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_6;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_NONE;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_MSI;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.Timing = 0x00100D14;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Analogue filter
  */
  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Digital filter
  */
  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief LPUART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_LPUART1_UART_Init(void)
{

  /* USER CODE BEGIN LPUART1_Init 0 */

  /* USER CODE END LPUART1_Init 0 */

  /* USER CODE BEGIN LPUART1_Init 1 */

  /* USER CODE END LPUART1_Init 1 */
  hlpuart1.Instance = LPUART1;
  hlpuart1.Init.BaudRate = 115200;
  hlpuart1.Init.WordLength = UART_WORDLENGTH_8B;
  hlpuart1.Init.StopBits = UART_STOPBITS_1;
  hlpuart1.Init.Parity = UART_PARITY_NONE;
  hlpuart1.Init.Mode = UART_MODE_TX_RX;
  hlpuart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  hlpuart1.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  hlpuart1.Init.ClockPrescaler = UART_PRESCALER_DIV1;
  hlpuart1.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  hlpuart1.FifoMode = UART_FIFOMODE_DISABLE;
  if (HAL_UART_Init(&hlpuart1) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetTxFifoThreshold(&hlpuart1, UART_TXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetRxFifoThreshold(&hlpuart1, UART_RXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_DisableFifoMode(&hlpuart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN LPUART1_Init 2 */

  /* USER CODE END LPUART1_Init 2 */

}

/**
  * @brief USART2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART2_UART_Init(void)
{

  /* USER CODE BEGIN USART2_Init 0 */

  /* USER CODE END USART2_Init 0 */

  /* USER CODE BEGIN USART2_Init 1 */

  /* USER CODE END USART2_Init 1 */
  huart2.Instance = USART2;
  huart2.Init.BaudRate = 38400;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_RTS_CTS;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  huart2.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart2.Init.ClockPrescaler = UART_PRESCALER_DIV1;
  huart2.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetTxFifoThreshold(&huart2, UART_TXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetRxFifoThreshold(&huart2, UART_RXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_DisableFifoMode(&huart2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART2_Init 2 */

  /* USER CODE END USART2_Init 2 */

}

/**
  * @brief USART3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART3_UART_Init(void)
{

  /* USER CODE BEGIN USART3_Init 0 */

  /* USER CODE END USART3_Init 0 */

  /* USER CODE BEGIN USART3_Init 1 */

  /* USER CODE END USART3_Init 1 */
  huart3.Instance = USART3;
  huart3.Init.BaudRate = 115200;
  huart3.Init.WordLength = UART_WORDLENGTH_8B;
  huart3.Init.StopBits = UART_STOPBITS_1;
  huart3.Init.Parity = UART_PARITY_NONE;
  huart3.Init.Mode = UART_MODE_TX_RX;
  huart3.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart3.Init.OverSampling = UART_OVERSAMPLING_16;
  huart3.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart3.Init.ClockPrescaler = UART_PRESCALER_DIV1;
  huart3.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart3) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetTxFifoThreshold(&huart3, UART_TXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetRxFifoThreshold(&huart3, UART_RXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_DisableFifoMode(&huart3) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART3_Init 2 */

  /* USER CODE END USART3_Init 2 */

}

/**
  * @brief SPI1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI1_Init(void)
{

  /* USER CODE BEGIN SPI1_Init 0 */

  /* USER CODE END SPI1_Init 0 */

  /* USER CODE BEGIN SPI1_Init 1 */

  /* USER CODE END SPI1_Init 1 */
  /* SPI1 parameter configuration*/
  hspi1.Instance = SPI1;
  hspi1.Init.Mode = SPI_MODE_MASTER;
  hspi1.Init.Direction = SPI_DIRECTION_2LINES;
  hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi1.Init.NSS = SPI_NSS_SOFT;
  hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_16;
  hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi1.Init.CRCPolynomial = 7;
  hspi1.Init.CRCLength = SPI_CRC_LENGTH_DATASIZE;
  hspi1.Init.NSSPMode = SPI_NSS_PULSE_ENABLE;
  if (HAL_SPI_Init(&hspi1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI1_Init 2 */

  /* USER CODE END SPI1_Init 2 */

}

/**
  * Enable DMA controller clock
  */
static void MX_DMA_Init(void)
{

  /* DMA controller clock enable */
  __HAL_RCC_DMAMUX1_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();

  /* DMA interrupt init */
  /* DMA1_Channel1_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Channel1_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel1_IRQn);
  /* DMA1_Channel2_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Channel2_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel2_IRQn);

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE();
  HAL_PWREx_EnableVddIO2();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOF, GPIO_PIN_7, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, GPIO_PIN_RESET);

  /*Configure GPIO pins : PE2 PE3 */
  GPIO_InitStruct.Pin = GPIO_PIN_2|GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF13_SAI1;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /*Configure GPIO pin : PC13 */
  GPIO_InitStruct.Pin = GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pins : PF0 PF1 PF2 */
  GPIO_InitStruct.Pin = GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_2;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_OD;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF4_I2C2;
  HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);

  /*Configure GPIO pin : PF7 */
  GPIO_InitStruct.Pin = GPIO_PIN_7;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);

  /*Configure GPIO pin : PF8 */
  GPIO_InitStruct.Pin = GPIO_PIN_8;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);

  /*Configure GPIO pins : PC1 PC2 PC3 PC4
                           PC5 */
  GPIO_InitStruct.Pin = GPIO_PIN_1|GPIO_PIN_2|GPIO_PIN_3|GPIO_PIN_4
                          |GPIO_PIN_5;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG_ADC_CONTROL;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pin : PA0 */
  GPIO_InitStruct.Pin = GPIO_PIN_0;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF1_TIM2;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pins : PA1 PA3 */
  GPIO_InitStruct.Pin = GPIO_PIN_1|GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG_ADC_CONTROL;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : PB0 */
  GPIO_InitStruct.Pin = GPIO_PIN_0;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF2_TIM3;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pin : PB1 */
  GPIO_InitStruct.Pin = GPIO_PIN_1;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG_ADC_CONTROL;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : PB2 PB6 */
  GPIO_InitStruct.Pin = GPIO_PIN_2|GPIO_PIN_6;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : PE7 PE8 PE9 PE10
                           PE11 PE12 PE13 */
  GPIO_InitStruct.Pin = GPIO_PIN_7|GPIO_PIN_8|GPIO_PIN_9|GPIO_PIN_10
                          |GPIO_PIN_11|GPIO_PIN_12|GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF1_TIM1;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /*Configure GPIO pins : PE14 PE15 */
  GPIO_InitStruct.Pin = GPIO_PIN_14|GPIO_PIN_15;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF3_TIM1_COMP1;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /*Configure GPIO pin : PB10 */
  GPIO_InitStruct.Pin = GPIO_PIN_10;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF1_TIM2;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : PB12 PB13 PB15 */
  GPIO_InitStruct.Pin = GPIO_PIN_12|GPIO_PIN_13|GPIO_PIN_15;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF13_SAI2;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pin : PB14 */
  GPIO_InitStruct.Pin = GPIO_PIN_14;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF14_TIM15;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pin : PD14 */
  GPIO_InitStruct.Pin = GPIO_PIN_14;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pin : PD15 */
  GPIO_InitStruct.Pin = GPIO_PIN_15;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF2_TIM4;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pin : PC6 */
  GPIO_InitStruct.Pin = GPIO_PIN_6;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF13_SAI2;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pin : PC7 */
  GPIO_InitStruct.Pin = GPIO_PIN_7;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF2_TIM3;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pins : PC8 PC9 PC10 PC11
                           PC12 */
  GPIO_InitStruct.Pin = GPIO_PIN_8|GPIO_PIN_9|GPIO_PIN_10|GPIO_PIN_11
                          |GPIO_PIN_12;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF12_SDMMC1;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pins : PA8 PA10 */
  GPIO_InitStruct.Pin = GPIO_PIN_8|GPIO_PIN_10;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF10_OTG_FS;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : PA9 */
  GPIO_InitStruct.Pin = GPIO_PIN_9;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : PD0 */
  GPIO_InitStruct.Pin = GPIO_PIN_0;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF9_CAN1;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pin : PD2 */
  GPIO_InitStruct.Pin = GPIO_PIN_2;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF12_SDMMC1;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pins : PB3 PB4 PB5 */
  GPIO_InitStruct.Pin = GPIO_PIN_3|GPIO_PIN_4|GPIO_PIN_5;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF6_SPI3;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pin : PE0 */
  GPIO_InitStruct.Pin = GPIO_PIN_0;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF2_TIM4;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(EXTI9_5_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);

  HAL_NVIC_SetPriority(EXTI15_10_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
